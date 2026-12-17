#include <Chunk/LightSample.hpp>
#include <Renderer/ItemRenderState.hpp>

#include "TestMain.hpp"

namespace
{
struct VerticalGradient
{
    mutable int reads = 0;
    lighting::LocalVoxelLight sampleSmoothedLight(const glm::vec3 &position) const
    {
        ++reads;
        // Exact cell-centre interpolation: red light at y=7.5, skylight
        // and blue light at y=8.5. The old fixture lift changes each by 1/8.
        const float t = std::clamp(position.y - 7.5f, 0.0f, 1.0f);
        return lighting::lerpLocalVoxelLight({0.f, {1.f, 0.f, 0.f}}, {1.f, {0.f, 0.f, 1.f}}, t);
    }
};
}

int main()
{
    const VerticalGradient gradient;
    ItemRenderState solo;
    solo.position = glm::vec3(-12.5f, 8.f, 1.5f);
    solo.bob = 0.05f;
    ItemRenderState remote{solo.position, 2u, 1.0f, -0.05f};
    ItemRenderState fixture{solo.position};
    resolveItemRenderLight(solo, gradient);
    resolveItemRenderLight(remote, gradient);
    resolveItemRenderLight(fixture, gradient);
    CHECK(gradient.reads == 3, "one sample per unresolved item");
    CHECK(solo.localSkylight == 0.5f && solo.localBlockRgb == glm::vec3(0.5f, 0.f, 0.5f),
          "use interpolated feet, without visual lift or bob");
    CHECK(remote.localSkylight == solo.localSkylight && remote.localBlockRgb == solo.localBlockRgb &&
          fixture.localSkylight == solo.localSkylight && fixture.localBlockRgb == solo.localBlockRgb,
          "solo, remote and fixture use the same anchor");

    ItemRenderState overridden{solo.position};
    overridden.localSkylight = 0.0f;
    overridden.localBlockRgb = glm::vec3(0.25f, 0.75f, 1.f);
    resolveItemRenderLight(overridden, gradient);
    CHECK(gradient.reads == 3 && overridden.localSkylight == 0.f &&
          overridden.localBlockRgb == glm::vec3(0.25f, 0.75f, 1.f),
          "explicit overrides, including zero skylight, bypass the sampler");
    return testmain::exitCode();
}
