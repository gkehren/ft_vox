#include "MobRenderer.hpp"
#include "ColorSpace.hpp"
#include "TextureMips.hpp"
#include <Vulkan/GraphicsPipelineBuilder.hpp>
#include <Vulkan/VkShader.hpp>
#include <Vulkan/VkUpload.hpp>
#include <Engine/Profiler.hpp>
#include <glm/gtc/matrix_access.hpp>
#include <utils.hpp>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <iostream>
#include <stdexcept>

MobRenderer::Textures::~Textures()
{
    if (!context)
        return;
    if (pool)
        vkDestroyDescriptorPool(context->getDevice(), pool, nullptr);
    if (sampler)
        vkDestroySampler(context->getDevice(), sampler, nullptr);
    for (auto &i : images)
        if (i.image)
            destroyImage(context->getAllocator(), context->getDevice(), i);
}

std::unique_ptr<MobRenderer::Textures> MobRenderer::prepareTextures(ImmediateCommands &imm,
                                                                    const std::string &pack, SamplerPolicy policy)
{
    ResourcePackReader customPack(pack);
    ResourcePackReader defaultPack(resourceRootPath() + "default-resource-pack.zip");
    auto result = std::make_unique<Textures>();
    result->context = m_context;
    VkDevice device = m_context->getDevice();
    VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    // Pixel-art contract (issue #160): NEAREST magnification keeps close-range
    // texels crisp; minification walks the full CPU-generated mip chain, whose
    // levels are UV-rect aware so every texel of a level belongs to exactly one
    // box face. Intra-level sampling stays NEAREST (faces are adjacent in the
    // atlas, LINEAR would blend them right at their shared border); mip
    // SELECTION stays LINEAR so minification transitions are smooth — that is
    // where the temporal gain comes from. Anisotropy stays off: mostly upright
    // box-model surfaces see no measurable gain to justify the sampler cost.
    // NearestMip0 reproduces the pre-#160 sampling for the A/B regression test
    // and LinearMips keeps intra-level bilinear as the seam-test reference.
    si.magFilter = VK_FILTER_NEAREST;
    si.minFilter = VK_FILTER_NEAREST;
    if (policy == SamplerPolicy::NearestMip0)
    {
        si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        si.maxLod = 0.0f; // clamp to mip 0 only
    }
    else
    {
        si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        // LinearMips (seam-test reference) keeps intra-level bilinear, which
        // blends adjacent faces right at their shared border; the shipping
        // Mipmapped path samples each level NEAREST for that reason.
        si.minFilter = policy == SamplerPolicy::LinearMips ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
        si.maxLod = VK_LOD_CLAMP_NONE;
    }
    si.minLod = 0.0f;
    si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    if (vkCreateSampler(device, &si, nullptr, &result->sampler) != VK_SUCCESS)
        throw std::runtime_error("Mob sampler failed");
    VkDescriptorPoolSize ps{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 12};
    VkDescriptorPoolCreateInfo pi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pi.maxSets = 6;
    pi.poolSizeCount = 1;
    pi.pPoolSizes = &ps;
    if (vkCreateDescriptorPool(device, &pi, nullptr, &result->pool) != VK_SUCCESS)
        throw std::runtime_error("Mob descriptor pool failed");

    // Stream-decode, mip-generate, and upload one mob texture at a time so
    // CPU pixels are released immediately after upload (no stb-to-vector copy
    // and no 6-image CPU peak). Enforce aggregate live+staging+chain budget
    // before allocating each GPU image or mip buffer (issue #487).
    const size_t oldGpuBytes = textureTexelBytes();
    size_t newGpuBytes = 0;
    std::vector<uint8_t> chain;
    for (size_t i = 0; i < 6; ++i)
    {
        DecodedMobImage pixels = loadSingleMobTexture(i, customPack, defaultPack, !pack.empty(), result->report);
        auto &img = result->images[i];
        const uint32_t width = uint32_t(pixels.width), height = uint32_t(pixels.height);
        // Full CPU-generated mip chain (issue #160): the same linear-light,
        // alpha-coverage-preserving filter as the terrain atlas, run per UV
        // face rectangle so neighboring box faces never blend into each other
        // on the CPU side and each face keeps its own alpha coverage.
        const uint32_t mips = texture_mips::mipLevelCount(width, height);
        const size_t chainSize = texture_mips::chainBytes(width, height);
        if (chainSize > kMaxMobReloadAggregateBytes ||
            newGpuBytes > kMaxMobReloadAggregateBytes - chainSize ||
            oldGpuBytes > kMaxMobReloadAggregateBytes - (newGpuBytes + chainSize))
        {
            throw std::runtime_error("Mob texture reload exceeds aggregate CPU/GPU memory budget");
        }
        img = createImage2D(m_context->getAllocator(), device, width, height,
                            colorspace::kAlbedoTextureFormat,
                            VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                            VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE, mips);
        chain.resize(chainSize);
        const auto faceRects = entities::mobTextureFaceRects(m_models, uint32_t(i), width, height);
        std::vector<texture_mips::MipRect> rects;
        rects.reserve(faceRects.size());
        for (const auto &r : faceRects)
            rects.push_back({r.x, r.y, r.w, r.h});
        texture_mips::generateLayerChainRects(width, height, pixels.pixels.get(), rects.data(), rects.size(),
                                              chain.data());
        // Release decoded CPU pixels before uploading the mip chain.
        pixels.pixels.reset();
        // Every level is resident before the descriptor set is written, and a
        // failure here unwinds the whole staging Textures bundle — the live
        // set committed by commitTextures() is never touched.
        uploadRgba8Image2DMipChain(m_context->getAllocator(), imm, img, chain.data(), VkDeviceSize(chain.size()));
        newGpuBytes += chainSize;
        VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        ai.descriptorPool = result->pool;
        ai.descriptorSetCount = 1;
        ai.pSetLayouts = &m_textureLayout;
        if (vkAllocateDescriptorSets(device, &ai, &result->sets[i]) != VK_SUCCESS)
            throw std::runtime_error("Mob descriptor allocation failed");
        std::array<VkDescriptorImageInfo, 2> images{
            {{result->sampler, img.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
             {m_shadowSampler, m_shadowView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}}};
        std::array<VkWriteDescriptorSet, 2> writes{};
        for (uint32_t j = 0; j < 2; ++j)
        {
            writes[j] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            writes[j].dstSet = result->sets[i];
            writes[j].dstBinding = j;
            writes[j].descriptorCount = 1;
            writes[j].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            writes[j].pImageInfo = &images[j];
        }
        vkUpdateDescriptorSets(device, 2, writes.data(), 0, nullptr);
    }
    return result;
}

size_t MobRenderer::textureTexelBytes() const
{
    size_t bytes = 0;
    if (!m_textures)
        return bytes;
    for (const auto &img : m_textures->images)
    {
        if (!img.image)
            continue;
        for (uint32_t level = 0; level < img.mipLevels; ++level)
            bytes += size_t(std::max(img.width >> level, 1u)) * std::max(img.height >> level, 1u) * 4;
    }
    return bytes;
}

size_t MobRenderer::textureMip0Bytes() const
{
    size_t bytes = 0;
    if (!m_textures)
        return bytes;
    for (const auto &img : m_textures->images)
        if (img.image)
            bytes += size_t(img.width) * img.height * 4;
    return bytes;
}

void MobRenderer::refreshShadowBinding(VkImageView shadowView, VkSampler shadowSampler)
{
    if (!m_textures || shadowView == VK_NULL_HANDLE || shadowSampler == VK_NULL_HANDLE)
        return;
    m_shadowView = shadowView;
    m_shadowSampler = shadowSampler;
    const auto device = m_context->getDevice();
    for (size_t i = 0; i < m_textures->sets.size(); ++i)
    {
        VkDescriptorImageInfo shadowInfo{m_shadowSampler, m_shadowView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet = m_textures->sets[i];
        write.dstBinding = 1;
        write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        write.pImageInfo = &shadowInfo;
        vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
    }
}

void MobRenderer::init(VkContext &context, ImmediateCommands &imm, VkDescriptorSetLayout frameLayout,
                       VkImageView shadow, VkSampler shadowSampler, VkFormat color, VkFormat depth,
                       const std::string &pack)
{
    m_context = &context;
    m_frameLayout = frameLayout;
    m_shadowView = shadow;
    m_shadowSampler = shadowSampler;
    const auto device = context.getDevice();
    // Static instancing batch table (issue #130): one batch per baked MobPart,
    // in species/model/part order so record() keeps texture runs bounded.
    for (const auto &model : m_models.models)
        if (model.parts.size() > kMaxPartsPerMob)
            throw std::runtime_error("Mob model exceeds renderer part capacity");
    m_batches.clear();
    for (size_t species = 0; species < entities::kMobSpeciesCount; ++species)
    {
        m_batchBegin[species] = uint32_t(m_batches.size());
        m_batchPartCount[species] = uint32_t(m_models.models[species].parts.size());
        for (const auto &part : m_models.models[species].parts)
            m_batches.push_back({part.firstVertex, part.vertexCount, part.texture});
    }
    if (m_batches.size() > kMaxBatches)
        throw std::runtime_error("Mob batch table exceeds compile-time capacity");
    std::array<VkDescriptorSetLayoutBinding, 2> bindings{
        {{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
         {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr}}};
    VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    li.bindingCount = 2;
    li.pBindings = bindings.data();
    if (vkCreateDescriptorSetLayout(device, &li, nullptr, &m_textureLayout) != VK_SUCCESS)
        throw std::runtime_error("Mob texture layout failed");
    std::array<VkDescriptorSetLayout, 2> layouts{frameLayout, m_textureLayout};
    VkPushConstantRange pc{VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(glm::mat4)};
    VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pl.setLayoutCount = 2;
    pl.pSetLayouts = layouts.data();
    pl.pushConstantRangeCount = 1;
    pl.pPushConstantRanges = &pc;
    if (vkCreatePipelineLayout(device, &pl, nullptr, &m_layout) != VK_SUCCESS)
        throw std::runtime_error("Mob pipeline layout failed");
    m_textures = prepareTextures(imm, pack);
    auto bytes = m_models.vertices.size() * sizeof(entities::MobVertex);
    m_vertices = createBuffer(context.getAllocator(), bytes,
                              VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                              VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE);
    uploadBuffer(context.getAllocator(), imm, m_vertices, m_models.vertices.data(), bytes);
    for (size_t i = 0; i < 2; ++i)
    {
        m_instances[i] = createBuffer(context.getAllocator(), kMaxParts * kMobPassCount * sizeof(Instance),
                                      VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, VMA_MEMORY_USAGE_AUTO,
                                      VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                                          VMA_ALLOCATION_CREATE_MAPPED_BIT);
        for (uint32_t pass = 0; pass < kMobPassCount; ++pass)
            m_draws[i][pass].reserve(kMaxBatches);
    }
    recreatePipelines(color, depth);
}

void MobRenderer::recreatePipelines(VkFormat color, VkFormat depth)
{
    // Extracted from init (review M17): the swapchain-recreate path must be
    // able to rebuild the mob pipelines when the HDR/depth formats change,
    // exactly like Sky/overlays — the caller waits the device first.
    const auto device = m_context->getDevice();
    if (m_color)
        vkDestroyPipeline(device, m_color, nullptr);
    if (m_indirect)
        vkDestroyPipeline(device, m_indirect, nullptr);
    if (m_shadow)
        vkDestroyPipeline(device, m_shadow, nullptr);
    m_color = m_indirect = m_shadow = VK_NULL_HANDLE;
    std::array<VkVertexInputBindingDescription, 2> vb{
        {{0, sizeof(entities::MobVertex), VK_VERTEX_INPUT_RATE_VERTEX},
         {1, sizeof(Instance), VK_VERTEX_INPUT_RATE_INSTANCE}}};
    std::array<VkVertexInputAttributeDescription, 9> va{
        {{0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(entities::MobVertex, position)},
         {1, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(entities::MobVertex, normal)},
         {2, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(entities::MobVertex, uv)}}};
    for (uint32_t i = 0; i < 4; ++i)
        va[3 + i] = {3 + i, 1, VK_FORMAT_R32G32B32A32_SFLOAT, i * 16};
    va[7] = {7, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 64};
    va[8] = {8, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 80};
    VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    vi.vertexBindingDescriptionCount = 2;
    vi.pVertexBindingDescriptions = vb.data();
    vi.vertexAttributeDescriptionCount = 9;
    vi.pVertexAttributeDescriptions = va.data();
    auto vert = loadShaderModule(device, resolveSpvPath("mob.vert.spv"));
    try
    {
        for (int kind = 0; kind < 3; ++kind)
        {
            const bool shadowPass = (kind == 1);
            const bool indirectPass = (kind == 2);
            const char *fragSpv = shadowPass ? "mob_shadow.frag.spv"
                                             : (indirectPass ? "mob_indirect.frag.spv" : "mob.frag.spv");
            auto frag = loadShaderModule(device, resolveSpvPath(fragSpv));
            try
            {
                VkPipelineShaderStageCreateInfo stages[2] = {
                    {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0,
                     VK_SHADER_STAGE_VERTEX_BIT, vert, "main", nullptr},
                    {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0,
                     VK_SHADER_STAGE_FRAGMENT_BIT, frag, "main", nullptr}};
                VkPipelineRasterizationStateCreateInfo rs{
                    VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
                rs.polygonMode = VK_POLYGON_MODE_FILL;
                rs.cullMode = VK_CULL_MODE_NONE;
                rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
                rs.lineWidth = 1;
                rs.depthBiasEnable = shadowPass;
                rs.depthBiasConstantFactor = 1.75f;
                rs.depthBiasSlopeFactor = 2.5f;
                VkPipelineDepthStencilStateCreateInfo ds{
                    VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
                ds.depthTestEnable = ds.depthWriteEnable = VK_TRUE;
                ds.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
                VkPipelineColorBlendAttachmentState blend{};
                blend.colorWriteMask = 0xf;
                GraphicsPipelineBuilder builder;
                builder.setLayout(m_layout)
                    .setShaderStages(stages, 2)
                    .setVertexInput(&vi)
                    .setRaster(rs)
                    .setDepth(ds);
                if (shadowPass)
                    builder.setNoColorAttachments().setRenderingFormats(nullptr, 0, depth);
                else
                    builder.setColorBlendAttachments(&blend, 1).setRenderingFormats(&color, 1, depth);
                VkPipeline &target = kind == 0 ? m_color : (kind == 1 ? m_shadow : m_indirect);
                target = builder.build(device);
            }
            catch (...)
            {
                destroyShaderModule(device, frag);
                throw;
            }
            destroyShaderModule(device, frag);
        }
    }
    catch (...)
    {
        destroyShaderModule(device, vert);
        throw;
    }
    destroyShaderModule(device, vert);
}
void MobRenderer::shutdown()
{
    if (!m_context)
        return;
    auto device = m_context->getDevice();
    m_context->waitIdle();
    m_textures.reset();
    if (m_color)
        vkDestroyPipeline(device, m_color, nullptr);
    if (m_indirect)
        vkDestroyPipeline(device, m_indirect, nullptr);
    if (m_shadow)
        vkDestroyPipeline(device, m_shadow, nullptr);
    if (m_layout)
        vkDestroyPipelineLayout(device, m_layout, nullptr);
    if (m_textureLayout)
        vkDestroyDescriptorSetLayout(device, m_textureLayout, nullptr);
    if (m_vertices.buffer)
        destroyBuffer(m_context->getAllocator(), m_vertices);
    for (auto &b : m_instances)
        if (b.buffer)
            destroyBuffer(m_context->getAllocator(), b);
    m_color = m_indirect = m_shadow = VK_NULL_HANDLE;
    m_layout = VK_NULL_HANDLE;
    m_textureLayout = VK_NULL_HANDLE;
    m_context = nullptr;
}
namespace
{
bool visible(const glm::mat4 &matrix, glm::vec3 position)
{
    const glm::vec4 center(position + glm::vec3(0, 0.8f, 0), 1);
    const auto r3 = glm::row(matrix, 3);
    const std::array<glm::vec4, 6> planes{r3 + glm::row(matrix, 0), r3 - glm::row(matrix, 0),
                                          r3 + glm::row(matrix, 1), r3 - glm::row(matrix, 1),
                                          glm::row(matrix, 2),      r3 - glm::row(matrix, 2)};
    for (auto &p : planes)
        if (glm::dot(p, center) < -1.6f * glm::length(glm::vec3(p)))
            return false;
    return true;
}
} // namespace
void MobRenderer::prepare(uint32_t frame, const FrameUBO &ubo,
                          const std::vector<entities::MobRenderState> &mobs, bool directionalShadows)
{
    PROFILE_SCOPE("MobPrepare");
    if (frame >= m_instances.size() || !m_context || !m_instances[frame].info.pMappedData || !m_textures)
        return;
    // Clamp + one-shot log instead of a frame-aborting throw (review §4.6):
    // the sim's population cap makes this unreachable, but a presentation
    // surface must degrade gracefully, not kill the frame. With the count
    // clamped, kMaxParts = kMaxPartsPerMob * kMaxMobCount also holds by
    // construction (init validates parts-per-model).
    size_t mobCount = mobs.size();
    if (mobCount > entities::kMaxMobCount)
    {
        static bool warned = false;
        if (!warned)
        {
            warned = true;
            std::cerr << "[mobs] input count " << mobCount << " exceeds renderer capacity "
                      << entities::kMaxMobCount << " — clamped\n";
        }
        mobCount = entities::kMaxMobCount;
    }
    m_visible = 0;
    const uint32_t passCount = directionalShadows ? kMobPassCount : 1;
    m_stats[frame] = {};
    m_passBase[frame] = {};
    auto &matrices = m_matrices[frame];
    matrices = {ubo.projection * ubo.view, ubo.cascadeMatrix0, ubo.cascadeMatrix1, ubo.cascadeMatrix2};
    auto &passDraws = m_draws[frame];
    for (auto &draws : passDraws)
        draws.clear();

    // Phase A — visibility once per mob, then per-pass instance counts for
    // every static batch. Fixed scratch indexed by batchId: no allocation.
    for (auto &counts : m_counts)
        counts.fill(0);
    for (size_t i = 0; i < mobCount; ++i)
    {
        const auto &mob = mobs[i];
        uint8_t mask = 0;
        for (uint32_t pass = 0; pass < passCount; ++pass)
            if (visible(matrices[pass], mob.position))
                mask |= uint8_t(1 << pass);
        m_masks[i] = mask;
        if (mask & 1)
            ++m_visible;
        if (!mask)
            continue;
        const size_t speciesIdx = static_cast<size_t>(mob.species);
        if (speciesIdx >= entities::kMobSpeciesCount)
            continue;
        const uint32_t begin = m_batchBegin[speciesIdx];
        const uint32_t end = begin + m_batchPartCount[speciesIdx];
        for (uint32_t batch = begin; batch < end; ++batch)
            for (uint32_t pass = 0; pass < passCount; ++pass)
                if (mask & (1 << pass))
                    ++m_counts[pass][batch];
    }

    // Prefix sums give every populated batch a contiguous instance range
    // inside its pass slice; slices are laid out back to back in the mapped
    // buffer as [camera][shadow0][shadow1][shadow2] and remain well below the
    // kMaxParts-per-pass budget.
    auto *instances = static_cast<Instance *>(m_instances[frame].info.pMappedData);
    uint32_t passBase = 0;
    for (uint32_t pass = 0; pass < passCount; ++pass)
    {
        m_passBase[frame][pass] = passBase;
        uint32_t running = 0;
        for (uint32_t batch = 0; batch < m_batches.size(); ++batch)
        {
            m_cursor[pass][batch] = running;
            const uint32_t count = m_counts[pass][batch];
            if (!count)
                continue;
            const Batch &spec = m_batches[batch];
            passDraws[pass].push_back({spec.firstVertex, spec.vertexCount, running, count, spec.texture});
            running += count;
        }
        if (running > kMaxParts)
            throw std::runtime_error("Mob part capacity exceeded");
        passBase += running;
        m_stats[frame][pass] = {uint32_t(passDraws[pass].size()), running};
    }

    // Atlas UV scale per batch, once per prepare instead of once per instance.
    for (uint32_t batch = 0; batch < m_batches.size(); ++batch)
    {
        const auto &image = m_textures->images[m_batches[batch].texture];
        m_uvScales[batch] = {1, float(image.width) / (2 * image.height), 0, 0};
    }

    // Phase B — build each mob-part instance exactly once, then scatter copies
    // into every visible pass slice. Transforms/light/UV are computed once; the
    // per-pass copies trade a few mapped writes for far fewer draw commands.
    for (size_t i = 0; i < mobCount; ++i)
    {
        const auto &mob = mobs[i];
        const uint8_t mask = m_masks[i];
        if (!mask)
            continue;
        const size_t speciesIdx = static_cast<size_t>(mob.species);
        if (speciesIdx >= entities::kMobSpeciesCount)
            continue;
        const uint32_t begin = m_batchBegin[speciesIdx];
        const float sky = (mob.localSkylight < 0.0f) ? 1.0f : std::clamp(mob.localSkylight, 0.0f, 1.0f);
        uint32_t batch = begin;
        for (const auto &part : m_models.models[speciesIdx].parts)
        {
            const Instance instance{entities::mobPartTransform(mob, part), m_uvScales[batch],
                                    {sky, mob.localBlockRgb.r, mob.localBlockRgb.g, mob.localBlockRgb.b}};
            for (uint32_t pass = 0; pass < passCount; ++pass)
                if (mask & (1 << pass))
                    instances[m_passBase[frame][pass] + m_cursor[pass][batch]++] = instance;
            ++batch;
        }
    }
    if (passBase)
        vmaFlushAllocation(m_context->getAllocator(), m_instances[frame].allocation, 0,
                           passBase * sizeof(Instance));
}

MobRenderer::BatchInfo MobRenderer::batchInfo(uint32_t batch) const
{
    if (batch >= m_batches.size())
        throw std::runtime_error("Mob batch index out of range");
    for (size_t species = 0; species < entities::kMobSpeciesCount; ++species)
    {
        if (batch >= m_batchBegin[species] && batch < m_batchBegin[species] + m_batchPartCount[species])
            return {m_batches[batch].firstVertex, m_batches[batch].vertexCount, m_batches[batch].texture,
                    entities::MobSpecies(species), batch - m_batchBegin[species]};
    }
    throw std::runtime_error("Mob batch table is inconsistent");
}

void MobRenderer::recordIndirect(VkCommandBuffer cmd, uint32_t frame, VkDescriptorSet frameSet)
{
    if (frame >= m_draws.size() || !m_textures)
        return;
    const auto &draws = m_draws[frame][0];
    if (draws.empty())
        return;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_indirect);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_layout, 0, 1, &frameSet, 0, nullptr);
    vkCmdPushConstants(cmd, m_layout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(glm::mat4),
                       &m_matrices[frame][0]);
    const std::array<VkBuffer, 2> buffers{m_vertices.buffer, m_instances[frame].buffer};
    const VkDeviceSize offsets[2] = {0, VkDeviceSize(m_passBase[frame][0]) * sizeof(Instance)};
    vkCmdBindVertexBuffers(cmd, 0, 2, buffers.data(), offsets);
    uint32_t texture = ~0u;
    for (const BatchDraw &batch : draws)
    {
        if (texture != batch.texture)
        {
            texture = batch.texture;
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_layout, 1, 1,
                                    &m_textures->sets[texture], 0, nullptr);
        }
        vkCmdDraw(cmd, batch.vertexCount, batch.instanceCount, batch.firstVertex, batch.firstInstance);
    }
}

void MobRenderer::record(VkCommandBuffer cmd, uint32_t frame, VkDescriptorSet frameSet, int cascade)
{
    if (frame >= m_draws.size() || cascade < -1 || cascade >= int(kMobPassCount) - 1 || !m_textures)
        return;
    const uint32_t pass = uint32_t(cascade + 1);
    const auto &draws = m_draws[frame][pass];
    if (draws.empty())
        return;
    PROFILE_SCOPE("MobDraw");
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, cascade < 0 ? m_color : m_shadow);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_layout, 0, 1, &frameSet, 0, nullptr);
    vkCmdPushConstants(cmd, m_layout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(glm::mat4),
                       &m_matrices[frame][pass]);
    const std::array<VkBuffer, 2> buffers{m_vertices.buffer, m_instances[frame].buffer};
    const VkDeviceSize offsets[2] = {0, VkDeviceSize(m_passBase[frame][pass]) * sizeof(Instance)};
    vkCmdBindVertexBuffers(cmd, 0, 2, buffers.data(), offsets);
    uint32_t texture = ~0u;
    for (const BatchDraw &batch : draws)
    {
        if (texture != batch.texture)
        {
            texture = batch.texture;
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_layout, 1, 1,
                                    &m_textures->sets[texture], 0, nullptr);
        }
        vkCmdDraw(cmd, batch.vertexCount, batch.instanceCount, batch.firstVertex, batch.firstInstance);
    }
}
