#include "Renderer/ShadowReceivers.hpp"
#include "TestMain.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <random>

namespace
{
constexpr int kSections = 16;
using Cull = shadow::ShadowReceiverCull<kSections>;
constexpr glm::vec3 kChunk(16.f, 256.f, 16.f);

// One frame of the renderer: camera, cascades and splits.
struct Frame
{
	glm::vec3 eye, front;
	glm::mat4 projection, view;
	std::array<glm::mat4, shadow::kCascadeCount> cascades{};
	glm::vec4 splits{};
	std::array<float, shadow::kCascadeCount> halfExtents{};
	unsigned resolution;

	Frame(glm::vec3 position, float yaw, float pitch, const glm::vec3 &sun, float far = 280.f,
	      unsigned mapSize = 1024, int count = shadow::kCascadeCount)
		: eye(position), resolution(mapSize)
	{
		yaw = glm::radians(yaw);
		pitch = glm::radians(pitch);
		front = {std::cos(yaw) * std::cos(pitch), std::sin(pitch), std::sin(yaw) * std::cos(pitch)};
		projection = glm::perspective(glm::radians(80.f), 16.f / 9.f, .1f, 4000.f);
		view = glm::lookAt(eye, eye + front, glm::vec3(0, 1, 0));
		shadow::buildCascadeUBOFromFront(eye, front, {0, 1, 0}, sun, .1f, far, 16.f / 9.f, 80.f, cascades, splits,
		                                 &halfExtents, mapSize, nullptr, nullptr, nullptr, count);
	}
	shadow::ReceiverSlices receivers() const { return {projection, view, eye, splits}; }
	Cull cull(int c, shadow::ReceiverSlice slice) const
	{
		return {projection, view, eye, cascades[c], slice, resolution, 16.f, 256.f, 16.f};
	}
	// A point of the view at an axial depth, x and y in [-1, 1].
	glm::vec3 at(float x, float y, float depth) const
	{
		const glm::vec4 local(x * depth / projection[0][0], y * depth / projection[1][1], -depth, 1.f);
		return glm::vec3(glm::inverse(view) * local);
	}
};

bool acceptsSection(const Cull &cull, const glm::vec3 &origin, int section)
{
	const auto distances = cull.planeDistances(origin);
	return cull.intersectsChunk(distances) && cull.intersectsSection(distances, section);
}

void addColumn(shadow::ReceiverSlices &receivers, const glm::vec3 &origin, float top)
{
	receivers.addBox(origin, origin + glm::vec3(16.f, top, 16.f));
}

void testReceiverSlices()
{
	const glm::vec3 sun = glm::normalize(glm::vec3(.6f, .7f, .35f));
	const Frame level({8.f, 100.f, 8.f}, 0.f, 0.f, sun);
	CHECK(level.receivers().slices()[0].empty() && level.receivers().slices()[1].empty() &&
	      level.receivers().slices()[2].empty(), "a frame without receivers needs no cascade");

	auto behind = level.receivers();
	addColumn(behind, {-64.f, 0.f, 0.f}, 256.f);
	CHECK(behind.slices()[0].empty(), "terrain behind the camera is no receiver");

	auto distant = level.receivers();
	addColumn(distant, {320.f, 0.f, 0.f}, 256.f);
	CHECK(distant.slices()[2].empty(), "terrain past the last split is no receiver");

	auto near = level.receivers();
	near.addBox({16.f, 90.f, 0.f}, {24.f, 100.f, 16.f});
	CHECK(!near.slices()[0].empty() && near.slices()[1].empty() && near.slices()[2].empty(),
	      "terrain at the feet needs the first cascade only");
	CHECK(near.slices()[0].nearDepth <= 8.f && near.slices()[0].farDepth >= 16.f, "slice covers the receiver");
	CHECK(!near.extends({16.f, 90.f, 0.f}, {24.f, 100.f, 16.f}), "a covered box does not extend the slice");
	CHECK(near.extends({24.f, 90.f, 0.f}, {40.f, 100.f, 16.f}), "a deeper box extends it");

	// The last 12% of a cascade also samples the next one.
	const float band = level.splits.x - .05f * level.splits.x;
	auto blend = level.receivers();
	blend.addSphere(level.at(0.f, 0.f, band), .3f);
	CHECK(!blend.slices()[0].empty() && !blend.slices()[1].empty(), "blend band needs both cascades");

	auto mob = level.receivers();
	mob.addSphere(level.at(.5f, .5f, 150.f), 1.6f);
	CHECK(mob.slices()[0].empty() && mob.slices()[1].empty() && !mob.slices()[2].empty(),
	      "a lone distant mob keeps its cascade");

	// Shafts cross the air of every cascade up to 96 blocks, even in a clear sky.
	auto air = level.receivers();
	air.addAir(96.f);
	CHECK(air.slices()[0].nearDepth <= 0.f && air.slices()[0].farDepth >= level.splits.x, "air fills cascade 0");
	CHECK(air.slices()[2].nearDepth <= level.splits.y && air.slices()[2].farDepth >= 96.f &&
	      air.slices()[2].farDepth < 100.f, "air needs the start of the last cascade only");

	const Frame pair({8.f, 100.f, 8.f}, 0.f, 0.f, sun, 96.f, 512, 2);
	auto two = pair.receivers();
	addColumn(two, {48.f, 0.f, 0.f}, 256.f);
	CHECK(!two.slices()[1].empty() && two.slices()[2].empty(), "inactive cascades stay unused");

	const shadow::ReceiverSlices unsupported(glm::mat4(1.f), level.view, level.eye, level.splits);
	for (const auto &slice : unsupported.slices())
		CHECK(!slice.empty(), "an unsupported camera keeps every cascade");
}

void testCasterCull()
{
	// Looking up over terrain, as the "sky" baseline scene: the shafts keep
	// every cascade, but no terrain stands between that air and the sun.
	const glm::vec3 noon = glm::normalize(glm::vec3(.3f, .9f, .3f));
	const Frame sky({0.f, 270.f, -24.f}, 35.f, 42.f, noon);
	auto air = sky.receivers();
	air.addAir(96.f);
	for (int c = 0; c < shadow::kCascadeCount; ++c)
	{
		CHECK(!air.slices()[c].empty(), "shafts keep the cascade");
		const auto cull = sky.cull(c, air.slices()[c]);
		CHECK(cull.active(), "supported camera");
		bool any = false;
		for (int x = -320; x <= 320; x += 16)
			for (int z = -320; z <= 320; z += 16)
				for (int section = 0; section < 12; ++section)
					any |= acceptsSection(cull, {x, 0, z}, section);
		CHECK(!any, "terrain below the view cannot shadow the sky");
	}

	// Low sun behind the camera: a tower behind it shadows the view ahead.
	const glm::vec3 low = glm::normalize(glm::vec3(-1.f, .3f, 0.f));
	const Frame ahead({8.f, 80.f, 8.f}, 0.f, -10.f, low);
	const auto cull = ahead.cull(1, {30.f, 78.f});
	CHECK(acceptsSection(cull, {-64.f, 0.f, 0.f}, 6), "caster behind the camera is kept");
	CHECK(!acceptsSection(cull, {160.f, 0.f, 0.f}, 4), "caster past the receivers is dropped");
	CHECK(!acceptsSection(cull, {-64.f, 0.f, 240.f}, 6), "unrelated corner of the map is dropped");
	CHECK(cull.intersectsSection(cull.planeDistances({-64.f, 0.f, 0.f}), kSections), "LOD ranges span the column");

	const Cull unavailable(glm::mat4(1.f), ahead.view, ahead.eye, ahead.cascades[0], {0.f, 100.f}, 1024,
	                       16.f, 256.f, 16.f);
	CHECK(!unavailable.active() && acceptsSection(unavailable, {4000.f, 0.f, 0.f}, 3), "unsupported view fails open");
}

// Whatever the camera and sun, a receiver the shader samples lies inside a
// slice of that cascade, and every section between it and the sun is drawn.
void testNeverRejectsNeededCaster()
{
	std::mt19937 rng(610);
	const auto pick = [&](float a, float b) { return std::uniform_real_distribution<float>(a, b)(rng); };
	int sampled = 0, lostReceivers = 0, lostCasters = 0, inactive = 0;
	for (int i = 0; i < 4000; ++i)
	{
		const glm::vec3 sun = glm::normalize(glm::vec3(pick(-1.f, 1.f), pick(.02f, 1.f), pick(-1.f, 1.f)));
		const glm::vec3 eye(pick(-9000.f, 9000.f), pick(5.f, 280.f), pick(-9000.f, 9000.f));
		const unsigned size = 512u << (rng() % 3);
		const Frame frame(eye, pick(-180.f, 180.f), pick(-89.f, 89.f), sun, pick(64.f, 512.f), size);
		const float depth = pick(.1f, frame.splits.z);
		const glm::vec3 receiver = frame.at(pick(-1.f, 1.f), pick(-1.f, 1.f), depth);
		if (glm::distance(glm::vec2(receiver.x, receiver.z), glm::vec2(eye.x, eye.z)) >= frame.splits.z)
			continue;
		auto receivers = frame.receivers();
		receivers.addSphere(receiver, .1f);

		// Cascade choice of sampleDirectionalShadow, blend band included.
		const int cascade = depth < frame.splits.x ? 0 : depth < frame.splits.y ? 1 : 2;
		const float start = cascade == 0 ? .1f : frame.splits[cascade - 1];
		const float edge = frame.splits[cascade] - .12f * std::max(frame.splits[cascade] - start, 1.f);
		for (int c = cascade; c <= (cascade < 2 && depth > edge ? cascade + 1 : cascade); ++c)
		{
			const auto slice = receivers.slices()[c];
			lostReceivers += slice.empty() || depth < slice.nearDepth || depth > slice.farDepth;
			const auto cull = frame.cull(c, slice);
			inactive += !cull.active();
			const float texel = 2.f * frame.halfExtents[c] / float(size);
			for (int j = 0; j < 16; ++j)
			{
				// Normal offset plus filter disk: at most nine texels.
				const glm::vec3 shift = glm::normalize(glm::vec3(pick(-1.f, 1.f), pick(-1.f, 1.f), pick(-1.f, 1.f)) + 1e-4f);
				const glm::vec3 caster = receiver + shift * texel * pick(0.f, 9.f) + sun * pick(0.f, 420.f);
				if (caster.y < 0.f || caster.y >= kChunk.y)
					continue;
				const glm::vec3 origin(std::floor(caster.x / 16.f) * 16.f, 0.f, std::floor(caster.z / 16.f) * 16.f);
				++sampled;
				lostCasters += !acceptsSection(cull, origin, int(caster.y / 16.f));
			}
		}
	}
	CHECK(sampled > 10000, "the random frames exercised the culling");
	CHECK(inactive < 40, "culling is available for almost every frame");
	CHECK(lostReceivers == 0, "every sampled receiver is inside its slice");
	CHECK(lostCasters == 0, "no caster between a receiver and the sun is rejected");
}
} // namespace

int main()
{
	testReceiverSlices();
	testCasterCull();
	testNeverRejectsNeededCaster();
	return testmain::exitCode();
}
