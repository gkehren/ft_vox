#pragma once

#include "Vulkan/VkContext.hpp"
#include "Vulkan/VkSwapchain.hpp"
#include "Vulkan/VkBuffer.hpp"
#include "Vulkan/VkImage.hpp"
#include "Vulkan/VkCommands.hpp"
#include "Vulkan/VkGpuProfiler.hpp"
#include "Engine/EngineDefs.hpp"
#include "Renderer/AutoExposure.hpp"
#include "Renderer/ColorSpace.hpp"
#include "Renderer/PostDefaults.hpp"

#include <glm/glm.hpp>
#include <volk.h>
#include <cstdint>

/// HDR targets + SSAO (half-res AO+normals → full-res bilateral upsample) /
/// bloom / god rays / composite + spatial AA (issue #143).
/// Sky is owned by SkyPass; this stack only owns fullscreen post + scene HDR/depth.
class PostStack
{
public:
	PostStack() = default;
	~PostStack();

	void init(VkContext &context, ImmediateCommands &imm, VkDescriptorSetLayout frameSetLayout,
			  VkFormat swapchainFormat, VkColorSpaceKHR swapchainColorSpace,
			  uint32_t width, uint32_t height, VkDescriptorSetLayout sceneLayout = VK_NULL_HANDLE,
			  VkDescriptorSet sceneSet = VK_NULL_HANDLE);
	void shutdown();
	void resize(uint32_t width, uint32_t height, VkFormat swapchainFormat,
				VkColorSpaceKHR swapchainColorSpace);

	AllocatedImage &hdrColor() { return m_hdr; }
	/// Sky mask of the legacy radial rays. Null unless that mode is enabled.
	AllocatedImage &godSource() { return m_godSource; }
	/// Create or release the mask when the mode changes (issue #576). Waits for
	/// the device, so call it outside command recording.
	void setLegacyRays(bool enabled);
	AllocatedImage &sceneDepth() { return m_sceneDepth; }
	VkFormat depthFormat() const { return m_depthFormat; }
	VkFormat hdrFormat() const { return m_hdrFormat; }
	uint32_t width() const { return m_width; }
	uint32_t height() const { return m_height; }
	VkFormat swapchainFormat() const { return m_swapchainFormat; }
	VkColorSpaceKHR swapchainColorSpace() const { return m_swapchainColorSpace; }
	colorspace::OutputTransfer outputTransfer() const { return m_outputTransfer; }
	bool swapchainRequiresSrgbEncode() const { return m_swapchainRequiresSrgbEncode; }

	/// Full-res AO read by the lit pass. Recreated by resize().
	const AllocatedImage &ambientOcclusion() const { return m_ssaoUp; }
	VkSampler nearestSampler() const { return m_nearestSampler; }
	/// Between the depth prepass and the lit pass: compute AO from the scene
	/// depth, or only prepare the images when it is disabled. Expects and
	/// leaves the depth image in DEPTH_STENCIL_ATTACHMENT_OPTIMAL.
	void recordSsao(VkCommandBuffer cmd, const PostProcessSettings &settings, const glm::mat4 &projection,
					VkGpuProfiler *profiler = nullptr);

	/// Before SkyPass::record: trace the sky clouds at half size into the first
	/// bloom level, which nothing reads until recordPost() overwrites it.
	void recordClouds(VkCommandBuffer cmd, VkDescriptorSet frameSet0);
	/// One image: the result of recordClouds(). Stable set, rewritten by resize().
	VkDescriptorSetLayout cloudSetLayout() const { return m_postSetLayout; }
	VkDescriptorSet cloudSet() const { return m_setBlur[0]; }

	/// Fullscreen post: exposure metering → bloom →
	/// depth-aware god rays → composite → FXAA 3.11 spatial AA (issue #143,
	/// when enabled: composite writes the LDR AA-source target, the FXAA pass
	/// renders the swapchain). frameDt drives the auto-exposure adaptation;
	/// profiler (optional) times the Exposure/Composite/SpatialAA sub-passes.
	/// foregroundClouds: the camera is high enough for clouds in front of terrain.
	void recordPost(VkCommandBuffer cmd,
					VkImage swapchainImage,
					VkImageView swapchainView,
					VkExtent2D extent,
					uint32_t frameIndex,
					VkDescriptorSet frameSet0,
					const PostProcessSettings &settings,
					const glm::vec2 &sunScreen,
					float sunVisibility,
					float time,
					const glm::mat4 &projection,
					float frameDt = 1.f / 60.f,
					VkGpuProfiler *profiler = nullptr,
					bool linearUiTarget = false,
					bool foregroundClouds = true);

	/// Start the next automatic frame from manual EV after a world change.
	void resetExposure() { m_forceSeed = true; }
	/// Debug readout: last value pulled from the frame slot's exposure
	/// snapshot. Populated ONLY by refreshExposureReadout - the render path
	/// performs no per-frame GPU->CPU traffic.
	const autoexposure::ExposureGpuState &exposureReadout() const { return m_exposureReadout; }
	/// Copy the given slot's snapshot to the CPU for debug display. Call
	/// after that slot's fence has been waited (beginFrame, or a synchronous
	/// tooling submit) and throttle (~10 Hz) - this is the only GPU->CPU
	/// traffic of the feature and it happens on demand, never per frame.
	void refreshExposureReadout(uint32_t frameIndex);
	/// 1x1 R32F adapted-exposure target (last recorded frame), for tooling
	/// readback. Layout is SHADER_READ_ONLY_OPTIMAL between frames.
	AllocatedImage &exposureTarget() { return m_lum1; }
	VkImage meteringLumImage(size_t i) const { return m_lum[i].image; }
	VkImage meteringLum1Image() const { return m_lum1.image; }

	/// Tooling only (synthetic-meter tests): runs the metering + adaptation
	/// chain on the CURRENT HDR content. The caller owns the HDR image — it
	/// must be in SHADER_READ_ONLY_OPTIMAL and already carry the desired
	/// synthetic pattern (cleared/copied by the caller) — and submits the
	/// command buffer synchronously so the CPU readout can observe the state
	/// right after. Uses dt = 0: the temporal state is untouched, only
	/// metered/target/clamp values are refreshed. No-op when
	/// fragmentStoresAndAtomics is unsupported.
	void recordExposureProbe(VkCommandBuffer cmd, uint32_t frameIndex,
							 const PostProcessSettings &settings);

#ifdef FT_VOX_POST_FINITE_TEST_SPV
	// Test build only. Call with 0 before init to select the probe instead of
	// the retail shader. Positive stages inject NaN or Inf at pixel 0
	// before that stage's finite check (1 = fog, 2 = shafts, 3 = grade).
	void injectNonFinitePost(int stage) { m_injectNonFinitePost = stage; }
#endif

private:
#ifdef FT_VOX_POST_FINITE_TEST_SPV
	int m_injectNonFinitePost{-1};
#endif
	void createTargets(uint32_t w, uint32_t h);
	void destroyTargets();
	void createGodSource();
	void writeGodRaysDescriptors();
	void createFixedTargets();
	void destroyFixedTargets();
	void createDefaultImages(ImmediateCommands &imm);
	void destroyDefaultImages();
	/// Descriptor set layouts + pool + sets + pipeline layouts (issue #156).
	/// Nothing here depends on the swapchain format/color space, so these
	/// objects live for the whole PostStack lifetime: created once by init(),
	/// destroyed only by shutdown(). A swapchain format change rebuilds only
	/// the graphics pipelines whose creation info encodes attachment formats.
	void createLayoutsAndDescriptors();
	void destroyLayoutsAndDescriptors();
	void createPipelines(VkFormat swapchainFormat, VkColorSpaceKHR swapchainColorSpace);
	void destroyPipelines();
	void createFullscreenQuad(ImmediateCommands &imm);
	void createSamplers();
	void createExposureBuffers();
	void destroyExposureBuffers();
	void writeExposureDescriptors();
	/// HDR → 64² → 16² → 4² log-luminance reduction + adaptation into the
	/// shared history buffer. When `probeOnly` is true, persistent history and
	/// CPU seed tracking are untouched and only snapshot/debug outputs update.
	void recordExposure(VkCommandBuffer cmd, uint32_t frameIndex,
						const PostProcessSettings &settings, float frameDt,
						bool probeOnly = false);
	bool autoExposureActive(const PostProcessSettings &settings) const;
	/// Fullscreen quad draw used by every post pass (dynamic rendering).
	/// set1 optionally binds a second descriptor set (composite: the frame
	/// set goes first, composite sources second — issue #144).
	void fsDraw(VkCommandBuffer cmd, VkPipeline pipe, VkPipelineLayout layout,
				VkDescriptorSet set, VkImageView outView, VkExtent2D outExt,
				const void *pc, uint32_t pcSize, VkDescriptorSet set1 = VK_NULL_HANDLE,
				VkDescriptorSet set2 = VK_NULL_HANDLE,
				VkAttachmentLoadOp load = VK_ATTACHMENT_LOAD_OP_DONT_CARE);
	void writeEffectDescriptors();
	void writeCompositeDescriptors(const PostCompositeSources &src,
								   uint32_t frameIndex);

	VkContext *m_context{nullptr};
	VkDescriptorSetLayout m_frameSetLayout{VK_NULL_HANDLE};

	VkFormat m_hdrFormat{VK_FORMAT_R16G16B16A16_SFLOAT};
	VkFormat m_depthFormat{VK_FORMAT_D32_SFLOAT};
	uint32_t m_width{0}, m_height{0};

	AllocatedImage m_hdr{};
	AllocatedImage m_godSource{};
	bool m_legacyRays{false};
	AllocatedImage m_sceneDepth{};
	/// Half, quarter, ... 1/64 of the scene size (issue #570).
	static constexpr int kBloomLevels = 6;
	std::array<AllocatedImage, kBloomLevels> m_bloom{};
	AllocatedImage m_godRays{};
	AllocatedImage m_ssao{};	  ///< Half-res RGBA8: r = raw AO, gb = encoded view normal.
	AllocatedImage m_ssaoUp{};	 ///< Full-res R8: bilateral-upsampled final AO.
	/// Full-res LDR AA source (issue #143): composite's tone-mapped/graded
	/// output, sRGB-encoded so the FXAA 3.11 pass runs edge detection on
	/// perceptual values. ALWAYS allocated (so the runtime toggle needs no
	/// reallocation), but only rendered into / sampled when spatial AA is
	/// enabled.
	AllocatedImage m_ldr{};

	/// Auto-exposure metering chain (issue #140): 64x64 / 16x16 / 4x4 R32F
	/// log-luminance reduction + 1x1 adapted-exposure debug target.
	AllocatedImage m_lum[3]{};
	AllocatedImage m_lum1{};
	static constexpr uint32_t kFramesInFlight = 2;
	/// ONE shared adaptation history: the temporal state is a single logical
	/// value, not a per-frame-in-flight one (see recordExposure for the
	/// ordering argument). Host-visible: GPU-written by exposure_adapt.frag.
	AllocatedBuffer m_exposureHistory{};
	/// Per-frame-in-flight CPU-visible snapshots of the history, written by
	/// the adapt pass and read by the debug UI after the slot fence wait.
	AllocatedBuffer m_exposureSnapshot[kFramesInFlight]{};
	autoexposure::ExposureGpuState m_exposureReadout{};
	bool m_lastAutoEnabled{false}; ///< auto-mode edge detection (seed on rising edge)
	bool m_forceSeed{true};		   ///< seed on first frame / after resource creation

	/// Always-valid 1×1 fallbacks for disabled effects (SHADER_READ_ONLY).
	AllocatedImage m_defaultBlack{};	// HDR black — bloom / god rays off
	AllocatedImage m_defaultWhiteR8{}; // R8 white — SSAO off (ao=1)

	VkSampler m_linearSampler{VK_NULL_HANDLE};
	VkSampler m_nearestSampler{VK_NULL_HANDLE};

	AllocatedBuffer m_quadVBO{};

	VkDescriptorSetLayout m_postSetLayout{VK_NULL_HANDLE};
	VkDescriptorSetLayout m_godSetLayout{VK_NULL_HANDLE};
	VkDescriptorSetLayout m_compositeSetLayout{VK_NULL_HANDLE};
	VkDescriptorSetLayout m_ssaoUpLayout{VK_NULL_HANDLE}; ///< ssaoUpsample: b0 half-res AO+normals (linear), b1 full-res depth (nearest).
	VkDescriptorSetLayout m_exposureSetLayout{VK_NULL_HANDLE}; ///< exposure_adapt: b0 4x4 log-lum, b1 history SSBO, b2 snapshot SSBO.
	VkDescriptorPool m_postPool{VK_NULL_HANDLE};
	VkDescriptorSet m_setExtract{VK_NULL_HANDLE};
	std::array<VkDescriptorSet, kBloomLevels> m_setBlur{};
	VkDescriptorSet m_setGodRays{VK_NULL_HANDLE};
	VkDescriptorSet m_setSsao{VK_NULL_HANDLE};
	VkDescriptorSet m_setSsaoUp{VK_NULL_HANDLE};
	/// Luminance reduction source sets (bind m_lum[0] / m_lum[1]).
	VkDescriptorSet m_setLumSrc[2]{};
	VkDescriptorSet m_setComposite[kFramesInFlight]{};
	/// FXAA 3.11 source set (issue #143): samples the sRGB-encoded LDR target.
	VkDescriptorSet m_setFxaa{VK_NULL_HANDLE};
	/// Adaptation sets: m_lum[2] sampler + shared history SSBO + per-slot
	/// snapshot SSBO.
	VkDescriptorSet m_exposureSets[kFramesInFlight]{};

	VkPipelineLayout m_postLayout1{VK_NULL_HANDLE};
	VkDescriptorSetLayout m_sceneLayout{VK_NULL_HANDLE};
	VkDescriptorSet m_sceneSet{VK_NULL_HANDLE};
	VkPipelineLayout m_shaftLayout{VK_NULL_HANDLE};
	VkPipeline m_shaftPipe{VK_NULL_HANDLE};
	VkPipelineLayout m_godLayout{VK_NULL_HANDLE};
	VkPipelineLayout m_ssaoLayout{VK_NULL_HANDLE};
	VkPipelineLayout m_ssaoUpPipeLayout{VK_NULL_HANDLE};
	VkPipelineLayout m_compositeLayout{VK_NULL_HANDLE};
	VkPipelineLayout m_exposureLayout{VK_NULL_HANDLE};

	VkPipeline m_cloudPipe{VK_NULL_HANDLE};
	VkPipeline m_extractPipe{VK_NULL_HANDLE};
	VkPipeline m_blurPipe{VK_NULL_HANDLE};
	VkPipeline m_bloomUpPipe{VK_NULL_HANDLE};
	VkPipeline m_godRaysPipe{VK_NULL_HANDLE};
	VkPipeline m_ssaoPipe{VK_NULL_HANDLE};
	VkPipeline m_ssaoUpPipe{VK_NULL_HANDLE};
	/// The composite pipelines are indexed by foregroundClouds (issue #611).
	std::array<VkPipeline, 2> m_compositePipe{};
	/// Same composite shader, but targeting the UNORM LDR AA-source target
	/// (issue #143) — the pipeline's color format must match the attachment.
	std::array<VkPipeline, 2> m_compositeLdrPipe{};
	VkPipeline m_fxaaPipe{VK_NULL_HANDLE};
	VkPipeline m_upscalePipe{VK_NULL_HANDLE};
	std::array<VkPipeline, 2> m_compositeUiPipe{};
	VkPipeline m_fxaaUiPipe{VK_NULL_HANDLE};
	VkPipeline m_upscaleUiPipe{VK_NULL_HANDLE};
	VkPipeline m_downsamplePipe{VK_NULL_HANDLE};
	VkPipeline m_adaptPipe{VK_NULL_HANDLE};

	VkFormat m_swapchainFormat{VK_FORMAT_UNDEFINED};
	VkColorSpaceKHR m_swapchainColorSpace{VK_COLOR_SPACE_SRGB_NONLINEAR_KHR};
	colorspace::OutputTransfer m_outputTransfer{colorspace::OutputTransfer::HardwareSrgb};
	bool m_swapchainRequiresSrgbEncode{false};
	PostCompositeSources m_lastCompositeSrc[kFramesInFlight] = {
		{true, true, true}, {true, true, true}}; // force first write per frame
};
