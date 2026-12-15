# WG-J6 — seed-42 repetitions on revision a087248

Six passes of `ft_vox --seed <s> --benchmark 15` (1920x1080, view 512, front bias 0.3,
VSync off, IMMEDIATE, 2 s warmup), executed one after another on the validated
revision. Reports are verbatim stdout, including the failing scenarios; they are
summarised in docs/worldgen-v4-final.md section 7.2.1.

| File | Seed | Scenario |
| --- | ---: | --- |
| pass1_seed42_first_process.txt | 42 | first benchmark process after the capture run |
| pass2_seed42_warm.txt | 42 | warm repeat |
| pass3_seed42_warm.txt | 42 | warm repeat |
| pass4_seed42_view_switch_1024.txt | 42 | view distance switched to 1024 at 25% |
| pass5_seed1337_control.txt | 1337 | control |
| pass6_seed863251_control.txt | 863251 | control |
