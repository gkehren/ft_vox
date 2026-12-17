/// Included after buildSceneTable so the exact same capture code can also
/// run against the Phase A harness. Keep renderer-specific probes separate.
void captureIntegrationMotion(VisualHarness &h, const fs::path &out)
{
	struct Route
	{
		const char *name;
		int seed;
		glm::vec3 eye, travel;
		float yaw, pitch, day, seconds;
	};
	const Route routes[] = {
		{"mountains", 1337, {6960, 221, -5240}, {-18, 12, -18}, -135, -31, .37f, 4},
		{"forest", -54321, {496, 116, -116}, {3, -9, 19}, 90, -30, .37f, 4},
		{"dry", 42, {800, 124, -1756}, {17, -8, -16}, -45, -24, .37f, 4},
		{"dawn", 42, {0, 114, -24}, {18, 7, 12}, 35, -22, .25f, 4},
		{"clouds", 1337, {-1664, 111, -4128}, {-5, -6, 21}, 110, -31, .37f, 90},
		{"river", 1337, {3019, 211, 3304}, {12, -28, 22}, 90, -73, .38f, 4},
		{"lake", 42, {797, 164, -610}, {5, -16, 20}, 90, -43, .38f, 4},
		{"coast", 1337, {7504, 134, -3408}, {12, -15, 20}, 90, -33, .38f, 4},
		{"underwater_deep", 4217, {}, {-2, 1, 0}, 180, -6, .5f, 4},
		{"water_cave_lava", 9001, {}, {2, -1, 2}, 45, -10, .25f, 4},
		{"sunset", 1337, {-1664, 150, -4128}, {-16, 5, 0}, 180, 7, .77f, 4},
		{"midnight", 42, {0, 142, -24}, {8, 8, 12}, 35, -17, 0, 4},
		{"flight", 42, {0, 175, -24}, {45, 114, 30}, 35, 18, .37f, 10},
		{"held_west", 718391, {-512, 170, 192}, {29, -26, 12}, 24, -36, .34f, 4},
		{"held_east", -817013, {768, 173, -288}, {-32, -19, 8}, 166, -38, .68f, 4},
	};
	const auto scenes = buildSceneTable();
	fs::create_directories(out);
	std::ofstream manifest;
	manifest.exceptions(std::ios::failbit | std::ios::badbit);
	manifest.open(out / "routes.csv");
	manifest << "scene,seed,voxels,x,y,z,yaw,pitch,day,seconds,dx,dy,dz\n";
	for (const auto &route : routes)
	{
		const std::string name = route.name;
		const SceneSpec *fixture = nullptr;
		if (name == "water_cave_lava" || name == "underwater_deep")
		{
			const auto it = std::find_if(scenes.begin(), scenes.end(), [&](const auto &s) { return name == s.name; });
			if (it == scenes.end() || it->seed != route.seed)
				throw std::runtime_error("missing integration fixture " + name);
			fixture = &*it;
		}
		h.beginScene(route.seed);
		h.shader() = ShaderParameters{};
		h.renderSettings() = RenderSettings{};
		h.post() = PostProcessSettings{};
		h.shader().dayTime = route.day;
		deriveSceneAtmosphere(h.shader(), h.renderSettings().maxRenderDistance);
		SceneRun run{h, {}, false};
		if (fixture)
			fixture->spot(run);
		else
			h.camera().setPosition(route.eye);
		const auto eye = h.camera().getPosition();
		h.buildArea(eye, fixture ? fixture->areaRadiusChunks : 9);
		if (fixture && fixture->fixture)
			fixture->fixture(run);
		if (run.worldEdited)
			h.remeshEditedChunks();
		if (fixture)
			checkWorkload(name, run);
		const auto d = route.travel;
		manifest << name << ',' << route.seed << ',' << h.fixtureChecksum() << ',' << eye.x << ',' << eye.y
				 << ',' << eye.z << ',' << route.yaw << ',' << route.pitch << ',' << route.day << ','
				 << route.seconds << ',' << d.x << ',' << d.y << ',' << d.z << '\n';
		for (int tier = 0; tier < 4; ++tier)
		{
			h.post().applyPreset(static_cast<GraphicsQualityPreset>(tier));
			h.post().autoExposureEnabled = false;
			h.post().exposure = 1.25f;
			h.post().underwater = fixture && fixture->underwater;
			h.renderer().applyShadowMapSize(h.post().shadowMapSize);
			const auto dir = out / name / std::to_string(tier);
			fs::create_directories(dir);
			constexpr int frames = 96;
			for (int frame = 0; frame < (tier == 2 ? frames : 1); ++frame)
			{
				const float u = float(frame) / float(frames - 1);
				h.camera().setPosition(eye + u * d);
				h.camera().setYawPitch(route.yaw + 8.f * u, route.pitch);
				const auto image = h.renderFrame(11.f + u * route.seconds, {});
				if (!image.valid() || h.lastNonFiniteSamples() ||
					!visual::writePng((dir / (std::to_string(frame) + ".png")).string(), image))
					throw std::runtime_error("invalid integration capture " + name);
			}
		}
	}
	manifest.close();
}
