#include "VisualHarness.hpp"
#include "Renderer/BiomeFog.hpp"

#include "Vulkan/ImageBarrier.hpp"
#include "Vulkan/VkLoadLibrary.hpp"
#include "Chunk/StreamHelpers.hpp"
#include "World/WorldCollisionView.hpp"
#include "utils.hpp"

#include <SDL3/SDL.h>
#include <glm/gtc/packing.hpp>

#include <algorithm>
#include <miniz.h>
#include <chrono>
#include <cstring>
#include <stdexcept>

bool VisualHarness::initDevice(std::ostream &log, uint32_t width, uint32_t height, bool canonicalFormat)
{
	if (!SDL_Init(SDL_INIT_VIDEO))
	{
		log << "SKIP: SDL video init failed: " << SDL_GetError() << "\n";
		return false;
	}
	m_sdlInit = true;
	if (!loadVulkanLibrary(&log))
	{
		log << "SKIP: no Vulkan loader available\n";
		shutdown();
		return false;
	}
	m_vulkanLoaded = true;
	m_window = SDL_CreateWindow("ft_vox visual tests", width, height, SDL_WINDOW_VULKAN | SDL_WINDOW_HIDDEN);
	if (!m_window)
	{
		log << "SKIP: window creation failed: " << SDL_GetError() << "\n";
		shutdown();
		return false;
	}
	try
	{
		m_context.init(m_window);
		m_contextInit = true;
		m_swapchain.init(m_context, width, height, true);
		m_swapchainInit = true;
	}
	catch (const std::exception &e)
	{
		log << "SKIP: Vulkan device/swapchain unavailable (" << e.what() << ")\n";
		shutdown();
		return false;
	}

	m_extent = m_swapchain.getExtent();
	m_targetFormat = m_swapchain.getImageFormat();

	// Golden-image contract (review P2): fixed resolution + 8-bit sRGB
	// composite. Anything else would compare against references produced
	// under a different resolution/encoding.
	if (m_extent.width != width || m_extent.height != height)
	{
		log << "SKIP: surface caps force extent " << m_extent.width << "x" << m_extent.height
			<< ", the golden contract requires " << width << "x" << height << "\n";
		shutdown();
		return false;
	}
	switch (m_targetFormat)
	{
	case VK_FORMAT_R8G8B8A8_SRGB:
	case VK_FORMAT_B8G8R8A8_SRGB:
		break;
	case VK_FORMAT_R8G8B8A8_UNORM:
	case VK_FORMAT_B8G8R8A8_UNORM:
		if (!canonicalFormat)
		{
			log << "Non-canonical SDR output: semantic comparisons only\n";
			break;
		}
		[[fallthrough]];
	default:
		log << "SKIP: swapchain chose non-sRGB8 format " << m_targetFormat
			<< ", the golden contract requires R8G8B8A8_SRGB/B8G8R8A8_SRGB\n";
		shutdown();
		return false;
	}

	try
	{
		m_imm.init(m_context);
		m_immInit = true;
		m_retire.init(m_context.getAllocator(), WorldRenderer::kMaxFramesInFlight);
		m_retireInit = true;
	}
	catch (const std::exception &e)
	{
		log << "SKIP: Vulkan command/retire init failed (" << e.what() << ")\n";
		shutdown();
		return false;
	}
	m_deviceReady = true;
	log << "VisualHarness device ready: " << m_extent.width << "x" << m_extent.height
		<< " format=" << m_targetFormat << " device=" << m_context.getDeviceProperties().deviceName << "\n";
	return true;
}

void VisualHarness::initRenderer(std::ostream &log)
{
	// Visual scenes never use async jobs (generateInitialArea is fully
	// synchronous); a small pool keeps RenderWorldBridge's contract satisfied.
	m_threadPool = std::make_unique<ThreadPool>(2);
	m_chunkPool = std::make_unique<ChunkPool>(estimateChunkPoolCapacity(512));
	m_renderer.init(m_context, m_swapchain, m_imm, m_retire, "");
	m_rendererInit = true;

	allocateTargets();
	m_gpu.init(m_context, WorldRenderer::kMaxFramesInFlight); // both FIF slots may be driven
	m_gpuInit = true;
	m_rendererReady = true;
	log << "VisualHarness renderer ready (Shadow/Opaque/Water/Sky + post)\n";
}

void VisualHarness::allocateTargets()
{
	// Offscreen composite target: same format the swapchain chose so the
	// bytes match what the on-screen path would present. Transfer source for
	// the test-only readback. The HDR target is copied in the same submit
	// for the pre-tonemap NaN/Inf scan (fp16, 8 bytes per pixel).
	auto device = m_context.getDevice();
	auto allocator = m_context.getAllocator();
	m_target = createImage2D(allocator, device, m_extent.width, m_extent.height, m_targetFormat,
							 VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
	m_readback = createBuffer(allocator, size_t(m_extent.width) * m_extent.height * 4,
							  VK_BUFFER_USAGE_TRANSFER_DST_BIT, VMA_MEMORY_USAGE_AUTO,
							  VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT);
	m_hdrReadback =
		createBuffer(allocator, size_t(m_extent.width) * m_extent.height * 8, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
					 VMA_MEMORY_USAGE_AUTO,
					 VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT);
}

void VisualHarness::releaseTargets()
{
	if (m_target.image)
		destroyImage(m_context.getAllocator(), m_context.getDevice(), m_target);
	if (m_readback.buffer)
		destroyBuffer(m_context.getAllocator(), m_readback);
	if (m_hdrReadback.buffer)
		destroyBuffer(m_context.getAllocator(), m_hdrReadback);
}

void VisualHarness::resizeOutput(VkExtent2D extent)
{
	// resizeOutput waits for idle before replacing the production targets.
	m_renderer.resizeOutput(extent, m_targetFormat, m_swapchain.getColorSpace());
	releaseTargets();
	m_extent = extent;
	allocateTargets();
}

void VisualHarness::shutdown()
{
	// Idempotent, stage-aware teardown (issue #482): safe to invoke after any
	// partial initDevice() or initRenderer() failure.
	if (m_contextInit)
		m_context.waitIdle();
	if (m_gpuInit)
	{
		m_gpu.shutdown();
		m_gpuInit = false;
	}
	m_chunkManager.reset();
	m_world.reset();
	m_terrain.reset();
	if (m_rendererInit)
	{
		m_renderer.shutdown();
		m_rendererInit = false;
	}
	if (m_contextInit)
		releaseTargets();
	if (m_retireInit)
	{
		m_retire.flush();
		m_retire.shutdown();
		m_retireInit = false;
	}
	m_threadPool.reset();
	m_chunkPool.reset();
	if (m_immInit)
	{
		m_imm.shutdown();
		m_immInit = false;
	}
	if (m_swapchainInit)
	{
		m_swapchain.shutdown();
		m_swapchainInit = false;
	}
	if (m_contextInit)
	{
		// Destroy device/instance before SDL unloads vulkan-1.dll: VkContext's
		// destructor would otherwise run after SDL_Vulkan_UnloadLibrary and call
		// volk entry points into an unloaded module (access violation at exit).
		m_context.shutdown();
		m_contextInit = false;
	}
	if (m_window)
	{
		SDL_DestroyWindow(m_window);
		m_window = nullptr;
	}
	if (m_vulkanLoaded)
	{
		SDL_Vulkan_UnloadLibrary();
		m_vulkanLoaded = false;
	}
	if (m_sdlInit)
	{
		SDL_Quit();
		m_sdlInit = false;
	}
	m_deviceReady = false;
	m_rendererReady = false;
}

autoexposure::ExposureGpuState VisualHarness::exposureMeterProbe(
	const VkClearColorValue &full, const VkClearColorValue *leftQuarter,
	const PostProcessSettings &settings)
{
	assert(m_rendererReady);
	AllocatedImage &hdr = m_renderer.hdrColor();
	VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};

	// Paint pass: -> COLOR_ATTACHMENT, full-frame clear + optional left-quarter
	// overlay via clear attachments (the HDR target has no TRANSFER_DST usage,
	// so no transfer clears). oldLayout = UNDEFINED is legal whatever the
	// current layout (the whole image is cleared afterwards: contents are
	// don't-care) - also valid on a fresh, never rendered target.
	m_imm.submitAndWait([&](VkCommandBuffer cmd) {
		cmdTransitionImageLayout(cmd, hdr.image, VK_IMAGE_LAYOUT_UNDEFINED,
								 VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
		VkRenderingAttachmentInfo ca{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
		ca.imageView = hdr.view;
		ca.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
		ca.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
		ca.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
		VkRenderingInfo ri{VK_STRUCTURE_TYPE_RENDERING_INFO};
		ri.renderArea = {{0, 0}, m_extent};
		ri.layerCount = 1;
		ri.colorAttachmentCount = 1;
		ri.pColorAttachments = &ca;
		// volk loads core-1.3 entry points only for a 1.3 instance; the
		// engine targets 1.2 + VK_KHR_dynamic_rendering (same fallback
		// pattern as PostStack::beginR/endR).
		auto beginRendering = vkCmdBeginRendering ? vkCmdBeginRendering : vkCmdBeginRenderingKHR;
		auto endRendering = vkCmdEndRendering ? vkCmdEndRendering : vkCmdEndRenderingKHR;
		beginRendering(cmd, &ri);
		VkClearRect rects[2] = {
			{{{0, 0}, {m_extent.width, m_extent.height}}, 0, 1},
			{{{0, 0}, {m_extent.width / 4, m_extent.height}}, 0, 1},
		};
		VkClearAttachment att{};
		att.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		att.colorAttachment = 0;
		att.clearValue.color = full;
		vkCmdClearAttachments(cmd, 1, &att, 1, rects);
		if (leftQuarter)
		{
			att.clearValue.color = *leftQuarter;
			vkCmdClearAttachments(cmd, 1, &att, 1, &rects[1]);
		}
		endRendering(cmd);
		cmdTransitionImageLayout(cmd, hdr.image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
									 VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
	});

	// Probe pass (own submit, dt = 0 leaves the history untouched), then an
	// on-demand refresh: the submit is synchronous, so the refresh observes
	// exactly the synthetic frame's state.
	m_imm.submitAndWait([&](VkCommandBuffer cmd) {
		m_renderer.recordExposureProbe(cmd, m_frameSlot, settings);
	});
	m_renderer.refreshExposureReadout(m_frameSlot); // synchronous submit: safe
	return m_renderer.exposureReadout();
}

// renderFrame has already synchronized and invalidated this mapped readback.
glm::vec3 VisualHarness::centerHdr() const
{
	const VkExtent2D scene = m_renderer.sceneExtent();
	const uint32_t w = scene.width ? scene.width : m_extent.width;
	const uint32_t h = scene.height ? scene.height : m_extent.height;
	const auto *rgb = static_cast<const uint16_t *>(m_hdrReadback.info.pMappedData)
					+ 4 * (size_t(h / 2) * w + w / 2);
	return {glm::unpackHalf1x16(rgb[0]), glm::unpackHalf1x16(rgb[1]), glm::unpackHalf1x16(rgb[2])};
}

std::array<size_t, 5> VisualHarness::surfaceTagCounts() const
{
    std::array<size_t, 5> counts{};
    for (uint8_t tag : surfaceTags())
        ++counts[tag];
    return counts;
}

std::vector<uint8_t> VisualHarness::surfaceTags() const
{
    const auto *pixels = static_cast<const uint16_t *>(m_hdrReadback.info.pMappedData);
    std::vector<uint8_t> tags(size_t(m_extent.width) * m_extent.height);
    for (size_t i = 0; i < tags.size(); ++i)
    {
        // 1 + n/512 advances two half-ULPs, 2 + n/512 advances one.
        const uint16_t alpha = pixels[i * 4 + 3];
        const bool diffuse = alpha >= 0x3c00 && alpha <= 0x3dfe && (alpha & 1) == 0;
        const bool lava = alpha >= 0x4000 && alpha <= 0x40ff;
        const bool water = alpha >= 0x4200 && alpha <= 0x42ff;
        tags[i] = alpha == 0 ? 0 : diffuse ? 1 : lava ? 2 : water ? 3 : 4;
    }
    return tags;
}

std::array<unsigned, 4> VisualHarness::waterDiagnostics() const
{
	std::array<unsigned, 4> counts{};
	const auto *rgba = static_cast<const uint16_t *>(m_hdrReadback.info.pMappedData);
	for (size_t i = 0; i < size_t(m_extent.width) * m_extent.height; ++i, rgba += 4)
	{
		const float red = glm::unpackHalf1x16(rgba[0]);
		if (red != 8.f && red != 9.f) continue;
		++counts[3];
		counts[0] += red == 9.f;
		counts[1] += glm::unpackHalf1x16(rgba[1]) == 1.f;
		counts[2] += glm::unpackHalf1x16(rgba[2]) == 1.f;
	}
	return counts;
}

VisualHarness::WaterCurrentReadback VisualHarness::waterCurrentReadback(int x0, int y0, int x1, int y1) const
{
	WaterCurrentReadback out;
	const auto *rgba = static_cast<const uint16_t *>(m_hdrReadback.info.pMappedData);
	for (int y = std::max(y0, 0); y < std::min(y1, int(m_extent.height)); ++y)
		for (int x = std::max(x0, 0); x < std::min(x1, int(m_extent.width)); ++x)
		{
			const auto *p = rgba + (size_t(y) * m_extent.width + x) * 4;
			const glm::vec2 m{glm::unpackHalf1x16(p[0]), glm::unpackHalf1x16(p[1])};
			if (m.x < 7.f || m.x > 9.f || m.y < 7.f || m.y > 9.f || p[3] != 0) continue;
			++out.waterPixels;
			if (glm::unpackHalf1x16(p[2]) <= 0.04f) continue;
			++out.flowingPixels;
			const glm::vec2 v = m - glm::vec2(8.f);
			out.sumDirection += glm::dvec2(v);
		}
	return out;
}

void VisualHarness::beginScene(int seed)
{
	if (m_deviceReady)
		m_context.waitIdle();
	m_retire.flush();
	m_drawList.clear();
	m_shadowList.clear();
	m_chunkManager.reset();
	m_world.reset();
	m_terrain = std::make_unique<TerrainGenerator>(seed);
	m_world = std::make_unique<VoxelWorld>(m_terrain.get(), m_threadPool.get());
	m_chunkManager = std::make_unique<RenderWorldBridge>(m_world.get(), m_threadPool.get(), m_chunkPool.get());
}

void VisualHarness::buildArea(const glm::vec3 &center, int radiusChunks)
{
	m_chunkManager->generateInitialArea(center, radiusChunks, m_context.getAllocator(), m_imm,
										m_renderer.arenas());
}

void VisualHarness::remeshEditedChunks()
{
	const auto halo = std::make_unique<ChunkLightHalo>();
	for (Chunk *chunk : m_chunkManager->getActiveChunks())
	{
		if (chunk->getState() != ChunkState::GENERATED)
			continue;
		m_world->ensureShellPopulated(chunk->worldChunk());
		// The game meshes with the light of all eight neighbors. Without it,
		// chunk borders under a roof would show false light steps.
		const glm::ivec3 at = glm::ivec3(glm::floor(chunk->getPosition() / float(CHUNK_SIZE)));
		const auto neighbor = [&](int dx, int dz) { return m_chunkManager->getChunk(at + glm::ivec3(dx, 0, dz)); };
		fillLightHaloFromNeighbors(*halo, chunk, neighbor(-1, 0), neighbor(1, 0), neighbor(0, -1), neighbor(0, 1),
			neighbor(-1, -1), neighbor(1, -1), neighbor(-1, 1), neighbor(1, 1));
		chunk->setLightHalo(halo.get());
		const bool meshed = chunk->generateMesh();
		chunk->setLightHalo(nullptr);
		if (!meshed)
			throw std::runtime_error("visual harness: generateMesh failed during remesh");
		chunk->uploadToGPU(m_context.getAllocator(), m_imm, m_renderer.arenas());
	}
}

void VisualHarness::simplifyDistantChunks(float distance)
{
	const glm::vec3 eye = m_camera.getPosition() - glm::vec3(CHUNK_SIZE * 0.5f);
	for (Chunk *chunk : m_chunkManager->getActiveChunks())
	{
		const glm::vec3 offset = chunk->getPosition() - eye;
		if (glm::length(glm::vec2(offset.x, offset.z)) <= distance)
			continue;
		m_world->ensureShellPopulated(chunk->worldChunk());
		chunk->setState(ChunkState::GENERATED);
		if (!chunk->generateLODMesh())
			throw std::runtime_error("visual harness: generateLODMesh failed");
		chunk->uploadToGPU(m_context.getAllocator(), m_imm, m_renderer.arenas());
	}
}

ShaderParameters VisualHarness::effectiveShader() const
{
	auto shader = m_shader;
	atmosphere::applyEnvironment(shader, m_chunkManager->sampleEnvironment(m_camera.getPosition()));
	if (m_cloudMoisture)
		shader.cloudMoisture = *m_cloudMoisture;
	return shader;
}

uint64_t VisualHarness::eligibleWaterDraws() const
{
	// Mirror WaterPass::record before capacity truncation, using its actual input list.
	uint64_t count = 0;
	for (const auto *chunk : m_drawList)
		if (chunk && chunk->hasRenderableWaterDraws())
			count += chunk->getCachedWaterDrawCount();
	return count;
}

uint32_t VisualHarness::fixtureChecksum() const
{
	// Hash the loaded CPU materials once after edits, in stable world order.
	auto chunks = m_chunkManager->activeChunksSnapshot();
	if (chunks.empty() || chunks.size() != m_world->chunkCount())
		throw std::runtime_error("incomplete fixture residency");
	std::sort(chunks.begin(), chunks.end(), [](const Chunk *a, const Chunk *b) {
		const auto &p = a->getPosition();
		const auto &q = b->getPosition();
		return p.x == q.x ? p.z < q.z : p.x < q.x;
	});
	mz_ulong crc = 0;
	for (const auto *chunk : chunks)
	{
		const auto *record = chunk->worldChunk();
		if (!record || !record->hasVoxelStorage())
			throw std::runtime_error("unavailable source voxels");
		const glm::ivec3 pos(record->getPosition());
		const auto key = std::to_string(pos.x) + "," + std::to_string(pos.z) + ":";
		crc = mz_crc32(crc, reinterpret_cast<const unsigned char *>(key.data()), key.size());
		static_assert(sizeof(Voxel) == 1);
		const auto &cells = record->voxelStorage()->voxels;
		crc = mz_crc32(crc, reinterpret_cast<const unsigned char *>(cells.data()), cells.size());
	}
	return uint32_t(crc);
}

VisualHarness::DrawWork VisualHarness::drawWork() const
{
	DrawWork work{};
	work.shadowChunks = m_shadowList.size();
	for (const auto *chunk : m_drawList)
	{
		if (!chunk)
			continue;
		if (chunk->hasRenderableOpaqueDraws())
		{
			++work.opaqueChunks;
			work.opaqueDraws += chunk->getCachedOpaqueDrawCount();
			for (uint32_t i = 0; i < chunk->getCachedOpaqueDrawCount(); ++i)
				work.opaqueIndices += chunk->cachedOpaqueDraws()[i].cmd.indexCount;
		}
		if (chunk->hasRenderableWaterDraws())
			for (uint32_t i = 0; i < chunk->getCachedWaterDrawCount(); ++i)
				work.waterIndices += chunk->cachedWaterDraws()[i].cmd.indexCount;
	}
	return work;
}

uint64_t VisualHarness::localBytes() const
{
	const auto allocator = m_context.getAllocator();
	const VkPhysicalDeviceMemoryProperties *props = nullptr;
	vmaGetMemoryProperties(allocator, &props);
	VmaBudget budgets[VK_MAX_MEMORY_HEAPS]{};
	vmaGetHeapBudgets(allocator, budgets);
	uint64_t bytes = 0;
	for (uint32_t i = 0; i < props->memoryHeapCount; ++i)
		if (props->memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)
			bytes += budgets[i].statistics.allocationBytes;
	return bytes;
}

visual::RgbaImage VisualHarness::renderFrame(float time, const std::vector<entities::MobRenderState> &mobs,
											 const std::vector<ItemRenderState> &items, double *recordMs)
{
	if (!m_rendererReady)
		return {};
	m_lastNonFinite = 0;
	std::vector<entities::MobRenderState> resolvedMobs = mobs;
	if (m_chunkManager)
	{
		for (auto &mob : resolvedMobs)
		{
			if (mob.localSkylight < 0.0f)
			{
				const auto light = m_chunkManager->sampleSmoothedLight(entities::mobLightSamplePosition(mob));
				mob.localSkylight = light.skylight;
				mob.localBlockRgb = light.blockRgb;
			}
		}
	}
	m_renderer.setMobs(resolvedMobs);
	// Dropped items (issue #229): the same derived-light resolution as mobs.
	std::vector<ItemRenderState> resolvedItems = items;
	if (m_chunkManager)
	{
		for (auto &item : resolvedItems)
			resolveItemRenderLight(item, *m_chunkManager);
	}
	m_renderer.setItemEntities(resolvedItems);
	// Single source of truth: the same far plane Engine / RenderWorldBridge use,
	// so golden frames are projected exactly like the shipped game.
	const float farPlane = computeCameraFarPlane(m_renderSettings.maxRenderDistance);
	const bool underwater = m_renderer.postSettings().underwater;
	if (underwater)
	{
		// Mirror the engine's local surface scan so scenes exercise the
		// submersion blend without per-scene plumbing (issue #144).
		WorldCollisionView world(*m_world);
		m_renderer.postSettings().underwaterSurfaceY =
			world.waterSurfaceAbove(glm::ivec3(glm::floor(m_camera.getPosition())));
	}
	const auto shader = effectiveShader();
	m_renderer.updateFrameUBO(m_frameSlot, m_camera, static_cast<float>(m_extent.width),
							  static_cast<float>(m_extent.height), farPlane, time, shader,
							  effectiveShadowCascadeFar(m_renderSettings), underwater,
							  m_chunkManager->sampleSmoothedLight(m_camera.getPosition()).skylight,
							  float(std::min(2 * m_renderSettings.minRenderDistance, m_renderSettings.maxRenderDistance)),
							m_waterGridEnabled ? m_chunkManager->sampleWaterGrid(m_camera.getPosition())
								  : RenderWorldBridge::WaterGrid{});

	m_chunkManager->updateVisibility(m_camera, static_cast<int>(m_extent.width),
									 static_cast<int>(m_extent.height), m_renderSettings);
	m_drawList.clear();
	m_shadowList.clear();
	m_chunkManager->collectDrawList(m_drawList);
	m_chunkManager->collectShadowList(m_shadowList, m_camera, m_renderSettings, shader.lightDirection);

	const uint64_t frame = m_frameCounter++;
	m_renderer.arenas().beginFrame(frame);
	m_retire.beginFrame(frame);

	const VkClearColorValue clearColor{{0.38f, 0.58f, 0.92f, 1.0f}};
	m_imm.submitAndWait([&](VkCommandBuffer cmd) {
		const auto start = std::chrono::steady_clock::now();
		m_renderer.recordFrameToImage(cmd, m_frameSlot, m_target.image, m_target.view, m_extent, m_drawList,
									  m_shadowList, clearColor, {}, &m_gpu);
		if (recordMs)
		{
			*recordMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
			return; // Timing samples omit both test-only transfers.
		}
		// LDR composite readback.
		cmdTransitionImageLayout(cmd, m_target.image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
								 VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
		VkBufferImageCopy region{};
		region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
		region.imageExtent = {m_extent.width, m_extent.height, 1};
		vkCmdCopyImageToBuffer(cmd, m_target.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, m_readback.buffer, 1,
							   &region);
		// HDR readback for the pre-tonemap NaN/Inf scan: recordPost leaves
		// the HDR target SHADER_READ_ONLY_OPTIMAL (PostStack composite).
		// Use the actual scene HDR extent (which may be < m_extent when renderScale < 1).
		const uint32_t hdrW = m_renderer.hdrColor().width;
		const uint32_t hdrH = m_renderer.hdrColor().height;
		vkbar::cmdTransitionColor(cmd, m_renderer.hdrColor().image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
								  VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_SHADER_READ_BIT,
								  VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
								  VK_PIPELINE_STAGE_TRANSFER_BIT);
		VkBufferImageCopy hdrRegion{};
		hdrRegion.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
		hdrRegion.imageExtent = {hdrW, hdrH, 1};
		vkCmdCopyImageToBuffer(cmd, m_renderer.hdrColor().image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
							   m_hdrReadback.buffer, 1, &hdrRegion);
		vkbar::cmdTransitionColor(cmd, m_renderer.hdrColor().image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
								  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_TRANSFER_READ_BIT,
								  VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
								  VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
		VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
		barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
		vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &barrier, 0,
							 nullptr, 0, nullptr);
	});

	m_gpu.markSubmitted(m_frameSlot);
	m_gpu.onSlotReady(m_frameSlot);
	if (recordMs)
		return {};
	auto scanNonFinite = [this](const AllocatedBuffer &buffer, size_t halfCount) {
		vmaInvalidateAllocation(m_context.getAllocator(), buffer.allocation, 0, VK_WHOLE_SIZE);
		auto *data = static_cast<const uint16_t *>(buffer.info.pMappedData);
		long long bad = 0;
		// fp16 NaN/Inf: exponent bits all set (sign ignored).
		for (size_t i = 0; i < halfCount; ++i)
			if ((data[i] & 0x7C00u) == 0x7C00u)
				++bad;
		return bad;
	};
	const uint32_t hdrW = m_renderer.hdrColor().width;
	const uint32_t hdrH = m_renderer.hdrColor().height;
	m_lastNonFinite = scanNonFinite(m_hdrReadback, size_t(hdrW) * hdrH * 4);
	vmaInvalidateAllocation(m_context.getAllocator(), m_readback.allocation, 0, VK_WHOLE_SIZE);
	auto *data = static_cast<uint8_t *>(m_readback.info.pMappedData);

	visual::RgbaImage image;
	image.width = m_extent.width;
	image.height = m_extent.height;
	image.pixels.assign(data, data + size_t(m_extent.width) * m_extent.height * 4);
	if (m_targetFormat == VK_FORMAT_B8G8R8A8_SRGB || m_targetFormat == VK_FORMAT_B8G8R8A8_UNORM)
		visual::swizzleBgraToRgba(image.pixels);
	return image;
}
