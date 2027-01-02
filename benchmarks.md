# Compiler timing baseline

How long does At take to produce one C11 translation unit, and how long does a C compiler take to turn that exact file into a relocatable object? Each timing column measures a separate compiler invocation. All times are wall-clock milliseconds, reported as the median of 11 warm runs with the observed minimum and maximum in parentheses.

Use point-demo for every compiler change. Also use the [pinned Warlock workload](#pinned-warlock-workload) for changes to parsing, resolution, specialization or C emission. Compare rows only when the workload revision, host, native compiler and flags match. Warlock's `main` branch keeps changing, so use it only to check that a full project compiles. Warlock rows from before December 25 measure earlier snapshots.

| Date | At revision | Workload and revision | Generated C lines | At → C | C → debug object | C → release object |
| --- | --- | --- | ---: | ---: | ---: | ---: |
| 2026-12-25 | `dacb106` | warlock-at · `0078230`, new pinned baseline⁶ | 46,610 | 78.24 (73.80–82.70) | 456.79 (436.81–504.13) | 1,751.20 (1,642.14–1,849.88) |
| 2026-12-25 | `dacb106` | point-demo · `dacb106`⁶ | 2,449 | 10.46 (10.00–12.20) | 54.14 (50.53–58.56) | 76.53 (73.73–83.58) |
| 2026-12-25 | `fd07751` | point-demo · `fd07751`, before publishing macOS debug symbols⁵ | 2,449 | 11.61 (10.12–12.57) | 56.18 (51.63–58.32) | 83.71 (75.69–85.66) |
| 2026-12-25 | `fd07751` + #67 fix | point-demo · `fd07751`, with macOS debug symbols published⁵ | 2,449 | 12.03 (9.87–26.53) | 56.29 (50.80–58.04) | 81.92 (76.18–83.03) |
| 2026-12-24 | `a4f4241` | point-demo · `a4f4241`, before deferring callback registration | 2,449 | 6.16 (4.60–9.08) | 88.28 (76.91–135.98) | 181.50 (139.97–231.79) |
| 2026-12-24 | `00e727f` | point-demo · `a4f4241`, with deferred callback registration | 2,449 | 5.86 (4.86–31.29) | 88.11 (73.01–103.74) | 163.87 (149.39–199.26) |
| 2026-12-23 | `472ac0e` | point-demo · `472ac0e`, before generic callback propagation | 2,449 | 5.09 (4.27–6.45) | 80.23 (69.95–93.24) | 166.25 (139.66–214.29) |
| 2026-12-23 | `09002c1` | point-demo · `472ac0e`, with generic callback propagation | 2,449 | 4.82 (4.37–8.99) | 81.90 (75.48–105.71) | 160.42 (145.26–190.30) |
| 2026-12-22 | `a4ee088` | point-demo · `a4ee088`, before parameter reflection | 2,449 | 5.48 (4.74–10.18) | 87.23 (76.15–154.95) | 171.03 (159.61–255.93) |
| 2026-12-22 | `a313124` | point-demo · `a4ee088`, with parameter reflection | 2,449 | 6.03 (5.09–8.69) | 90.34 (76.46–142.54) | 167.09 (153.82–209.68) |
| 2026-12-17 | `4048f81` | point-demo · `4048f81`, before callback inference | 2,449 | 4.44 (4.14–4.89) | 75.15 (69.02–121.40) | 144.69 (130.35–208.81) |
| 2026-12-17 | `5a6e642` | point-demo · `4048f81`, with callback inference | 2,449 | 4.44 (4.08–6.00) | 71.11 (65.84–105.38) | 141.32 (132.70–222.88) |
| 2026-12-17 | `aca1fc6` | point-demo · `30e3791`, before requiring explicit fallbacks | 2,449 | 5.46 (4.54–16.72) | 78.25 (72.36–119.64) | 150.00 (137.41–166.15) |
| 2026-12-17 | `446a545` | point-demo · `30e3791`, with explicit fallbacks required | 2,449 | 4.58 (4.29–5.62) | 73.96 (68.85–132.32) | 137.23 (128.34–159.95) |
| 2026-12-17 | `2db645c` | point-demo · `80711f8`, before enforcing explicit returns | 2,504 | 5.07 (4.22–9.02) | 80.21 (70.73–113.97) | 149.76 (136.35–211.82) |
| 2026-12-17 | `5b22ce8` | point-demo · `80711f8`, with explicit returns | 2,440 | 5.09 (4.46–8.06) | 77.63 (65.41–88.08) | 152.83 (140.80–170.95) |
| 2026-12-17 | `127dfd3` | point-demo · `127dfd3`, before single-arm shorthands | 2,433 | 5.26 (4.94–7.81) | 84.93 (78.71–121.16) | 155.16 (135.58–203.34) |
| 2026-12-17 | `2016cd0` | point-demo · `127dfd3`, with single-arm shorthands | 2,433 | 5.34 (4.58–15.85) | 86.86 (74.68–157.80) | 170.86 (136.87–253.97) |
| 2026-12-17 | `8421688` | point-demo · `8421688`, before exception messages | 2,433 | 6.63 (4.60–15.66) | 82.20 (67.70–104.70) | 161.06 (150.13–212.74) |
| 2026-12-17 | `d513305` | point-demo · `8421688`, with exception messages | 2,433 | 5.57 (4.14–13.27) | 81.23 (69.87–95.71) | 149.74 (135.09–188.61) |
| 2026-12-11 | `acaf6cf` | point-demo · `acaf6cf`, before `root.at` rename⁴ | 2,360 | 3.99 (3.66–5.97) | 71.55 (64.16–88.22) | 144.24 (132.96–188.67) |
| 2026-12-11 | `fe1ba08` | point-demo · `acaf6cf`, with `root.at` rename⁴ | 2,360 | 3.97 (3.53–7.79) | 70.06 (64.62–132.28) | 133.56 (126.00–206.75) |
| 2026-12-03 | `a091501` | point-demo · `a091501` | 2,238 | 4.02 (3.72–4.79) | 67.12 (63.48–100.83) | 133.36 (123.59–161.67) |
| 2026-12-03 | `a091501` | warlock-at · `1a6e8de` | 25,185 | 31.48 (28.88–42.85) | 633.99 (607.96–728.22) | 1,671.76 (1,572.22–1,790.46) |
| 2026-12-03 | `74f0855` | point-demo · `74f0855` | 2,238 | 3.99 (3.69–4.57) | 64.51 (60.42–97.48) | 130.29 (123.53–158.85) |
| 2026-12-03 | `480e7b4` | point-demo · `74f0855` | 2,238 | 4.58 (3.78–7.22) | 67.02 (61.59–90.63) | 132.61 (127.58–168.43) |
| 2026-12-03 | `74f0855` | warlock-at · `1a6e8de` | 25,185 | 31.64 (29.10–37.56) | 675.35 (608.18–750.14) | 1,696.15 (1,503.00–1,845.63) |
| 2026-12-03 | `480e7b4` | warlock-at · `1a6e8de` | 25,185 | 33.58 (30.46–41.55) | 719.50 (623.96–763.38) | 1,698.48 (1,567.90–1,886.14) |
| 2026-12-03 | `480e7b4` | warlock-at · `ea7e480`, individual writes¹ | 24,407 | 31.22 (28.88–38.91) | 616.01 (587.21–722.65) | 1,543.73 (1,441.33–1,690.37) |
| 2026-12-03 | `480e7b4` | warlock-at · `5a96f92`, batched writes¹ | 24,466 | 29.95 (28.64–45.42) | 614.52 (588.79–656.86) | 1,512.18 (1,429.62–1,650.11) |
| 2026-12-03 | `cfa7029` | point-demo · `74f0855` | 2,238 | 3.95 (3.74–7.08) | 65.92 (61.35–93.60) | 126.50 (120.59–179.46) |
| 2026-12-03 | `ac11076` | point-demo · `74f0855` | 2,238 | 3.97 (3.67–6.32) | 63.26 (59.83–98.63) | 124.71 (118.93–139.41) |
| 2026-12-03 | `cfa7029` | warlock-at · `1a6e8de` | 25,185 | 31.84 (29.06–39.62) | 608.80 (592.99–756.64) | 1,554.58 (1,483.22–1,643.83) |
| 2026-12-03 | `ac11076` | warlock-at · `1a6e8de` | 25,185 | 33.71 (29.19–37.07) | 639.65 (602.40–776.20) | 1,608.02 (1,454.51–1,676.87) |
| 2026-12-03 | `28cea48` | point-demo · `28cea48` | 2,298 | 3.96 (3.61–4.42) | 63.56 (61.03–73.49) | 124.16 (115.18–151.78) |
| 2026-12-03 | `4b3691f` | point-demo · `28cea48` | 2,298 | 4.02 (3.75–4.97) | 65.10 (60.53–71.70) | 124.43 (117.85–167.37) |
| 2026-12-03 | `28cea48` | warlock-at · `1a6e8de` | 25,185 | 30.08 (27.98–35.94) | 643.55 (609.09–728.57) | 1,597.10 (1,502.72–1,733.61) |
| 2026-12-03 | `4b3691f` | warlock-at · `1a6e8de` | 25,185 | 35.22 (31.73–49.65) | 648.82 (599.31–768.63) | 1,605.49 (1,520.47–1,854.93) |
| 2026-12-03 | `c8a8ac2` | point-demo · `c8a8ac2` | 2,283 | 3.78 (3.63–4.05) | 63.06 (60.95–66.47) | 124.23 (120.91–144.54) |
| 2026-12-03 | `51fe113` | point-demo · `51fe113` | 2,280 | 4.35 (3.80–4.96) | 69.95 (63.01–100.27) | 138.52 (126.58–208.05) |
| 2026-12-03 | `c8a8ac2` | warlock-at · `1a6e8de` | 25,185 | 32.13 (29.25–36.89) | 644.17 (597.14–725.84) | 1,571.62 (1,517.97–1,685.36) |
| 2026-12-03 | `51fe113` | warlock-at · `1a6e8de`, migrated declarations | 25,185 | 36.02 (30.32–58.75) | 678.17 (620.63–748.88) | 1,608.64 (1,523.08–1,770.05) |
| 2026-12-03 | `d6a67b5` | point-demo · `d6a67b5` | 2,280 | 3.97 (3.70–4.40) | 64.33 (60.27–73.39) | 126.72 (121.94–170.46) |
| 2026-12-03 | `90dda5d` | point-demo · `d6a67b5` | 2,280 | 3.96 (3.74–7.33) | 63.64 (60.05–88.74) | 125.00 (120.24–168.64) |
| 2026-12-03 | `d6a67b5` | warlock-at · `bf4a469` | 25,244 | 31.11 (27.71–44.84) | 648.52 (594.35–787.17) | 1,633.73 (1,560.19–1,740.84) |
| 2026-12-03 | `90dda5d` | warlock-at · `bf4a469` | 25,244 | 30.87 (29.30–34.92) | 644.70 (594.27–731.44) | 1,592.91 (1,485.99–1,720.43) |
| 2026-12-04 | `744a980` | point-demo · `d6a67b5` | 2,280 | 4.07 (3.84–11.96) | 67.74 (62.75–145.90) | 130.99 (126.52–179.07) |
| 2026-12-04 | `744a980` | warlock-at · `bf4a469` | 25,244 | 32.93 (30.45–43.20) | 674.27 (598.05–773.74) | 1649.30 (1574.58–1810.72) |
| 2026-12-04 | `52c91a1` | point-demo · `d6a67b5` | 2,280 | 4.39 (3.90–7.30) | 66.10 (63.38–91.30) | 142.28 (123.99–209.23) |
| 2026-12-04 | `52c91a1` | warlock-at · `bf4a469` | 25,244 | 36.37 (31.84–53.04) | 685.21 (626.90–764.52) | 1752.64 (1609.34–2009.36) |
| 2026-12-05 | `26c4a78` | point-demo · `d6a67b5` | 2,280 | 4.72 (3.89–6.16) | 72.28 (65.96–88.26) | 139.54 (127.30–181.78) |
| 2026-12-05 | `1c5a4be` | point-demo · `d6a67b5` | 2,288 | 4.06 (3.81–6.92) | 68.92 (64.41–118.07) | 133.82 (126.48–166.38) |
| 2026-12-05 | `26c4a78` | warlock-at · `bf4a469` | 25,244 | 35.18 (30.08–44.47) | 727.81 (632.17–839.72) | 1,809.98 (1,688.40–1,997.16) |
| 2026-12-05 | `1c5a4be` | warlock-at · `bf4a469` | 25,252 | 34.88 (30.19–93.54) | 673.77 (619.21–802.65) | 1,674.89 (1,592.08–1,800.43) |
| 2026-12-05 | `517b07c` | point-demo · `d6a67b5`, annotated² | 2,288 | 4.37 (3.96–7.61) | 71.07 (65.06–80.49) | 142.08 (129.64–189.87) |
| 2026-12-05 | `f1827cc` | point-demo · `d6a67b5`, annotated² | 2,288 | 4.72 (4.13–6.36) | 72.96 (64.80–115.73) | 127.62 (124.58–154.82) |
| 2026-12-05 | `517b07c` | warlock-at · `bf4a469`, annotated² | 25,261 | 31.93 (29.40–46.26) | 672.03 (610.03–781.39) | 1,660.14 (1,506.71–1,717.64) |
| 2026-12-05 | `f1827cc` | warlock-at · `bf4a469`, annotated² | 25,261 | 34.56 (30.81–48.71) | 694.64 (614.76–757.90) | 1,725.76 (1,605.36–1,919.24) |
| 2026-12-05 | `0f67f8d` | point-demo · `d6a67b5`, annotated³ | 2,288 | 4.55 (3.97–9.11) | 73.85 (68.73–98.76) | 141.92 (124.26–202.25) |
| 2026-12-05 | `b86fdcc` | point-demo · `d6a67b5`, annotated³ | 2,288 | 4.02 (3.79–32.73) | 65.79 (61.66–79.74) | 134.04 (129.86–184.82) |
| 2026-12-05 | `0f67f8d` | warlock-at · `bf4a469`, annotated³ | 25,261 | 34.33 (31.23–40.85) | 665.85 (591.39–766.19) | 1,615.53 (1,560.98–1,824.35) |
| 2026-12-05 | `b86fdcc` | warlock-at · `bf4a469`, annotated³ | 25,261 | 31.65 (28.80–34.96) | 671.58 (584.07–706.66) | 1,689.68 (1,575.57–1,815.94) |
| 2026-12-05 | `1457615` | point-demo · `d6a67b5`, annotated³ | 2,288 | 4.14 (3.61–7.87) | 64.93 (61.38–93.47) | 132.79 (122.72–169.35) |
| 2026-12-05 | `1457615` | warlock-at · `bf4a469`, annotated³ | 25,261 | 32.82 (27.65–44.85) | 625.19 (597.95–783.86) | 1,597.26 (1,542.80–1,679.42) |
| 2026-12-05 | `d71077a` | point-demo · `d6a67b5`, annotated³ | 2,288 | 4.74 (3.84–11.67) | 70.48 (63.81–90.23) | 137.53 (123.51–195.65) |
| 2026-12-05 | `d71077a` | warlock-at · `bf4a469`, annotated³ | 25,261 | 29.29 (28.42–31.66) | 621.10 (596.99–691.11) | 1,560.55 (1,528.40–1,651.99) |
| 2026-12-05 | `50f9c22` | point-demo · `d6a67b5`, annotated³ | 2,288 | 3.82 (3.59–6.66) | 65.56 (61.66–77.01) | 134.77 (123.05–164.41) |
| 2026-12-05 | `93c0e6f` | point-demo · `d6a67b5`, annotated³ | 2,288 | 3.89 (3.74–4.99) | 63.99 (62.94–105.22) | 129.27 (123.49–164.36) |
| 2026-12-05 | `50f9c22` | warlock-at · `bf4a469`, annotated³ | 25,261 | 32.56 (30.69–48.25) | 626.02 (587.86–839.48) | 1,619.28 (1,537.68–1,682.67) |
| 2026-12-05 | `93c0e6f` | warlock-at · `bf4a469`, annotated³ | 25,261 | 30.38 (28.40–50.20) | 622.80 (589.79–734.63) | 1,599.69 (1,517.13–1,728.70) |
| 2026-12-05 | `930c0eb` | point-demo · `d6a67b5`, annotated³ | 2,288 | 4.01 (3.72–6.26) | 67.12 (61.99–104.17) | 129.12 (124.19–166.34) |
| 2026-12-05 | `4a706d9` | point-demo · `d6a67b5`, annotated³ | 2,288 | 3.96 (3.71–6.46) | 63.17 (61.32–92.48) | 128.13 (121.82–197.42) |
| 2026-12-05 | `930c0eb` | warlock-at · `bf4a469`, annotated³ | 25,261 | 31.52 (29.52–38.42) | 628.70 (596.91–758.68) | 1,640.42 (1,523.83–1,714.27) |
| 2026-12-05 | `4a706d9` | warlock-at · `bf4a469`, annotated³ | 25,261 | 29.86 (28.24–35.55) | 633.12 (611.14–707.00) | 1,609.80 (1,536.99–1,640.67) |
| 2026-12-05 | `30a8656` | point-demo · `d6a67b5`, annotated³ | 2,288 | 3.91 (3.68–5.18) | 69.88 (61.29–105.59) | 129.41 (121.30–152.27) |
| 2026-12-05 | `98ad167` | point-demo · `d6a67b5`, annotated³ | 2,287 | 4.16 (3.82–4.74) | 66.05 (62.03–93.05) | 129.70 (123.46–138.98) |
| 2026-12-05 | `30a8656` | warlock-at · `bf4a469`, annotated³ | 25,261 | 30.88 (29.22–33.00) | 615.39 (598.36–737.35) | 1,590.80 (1,526.29–1,739.78) |
| 2026-12-05 | `98ad167` | warlock-at · `bf4a469`, annotated³ | 25,246 | 32.81 (29.83–38.32) | 637.05 (583.82–708.34) | 1,566.12 (1,469.48–1,912.36) |
| 2026-12-06 | `fe6b3b5` | point-demo · `d6a67b5`, annotated³ | 2,287 | 3.94 (3.68–11.26) | 70.56 (62.86–84.78) | 142.15 (124.97–164.92) |
| 2026-12-06 | `b1bb875` | point-demo · `d6a67b5`, annotated³ | 2,287 | 3.94 (3.86–6.65) | 63.85 (61.91–80.85) | 127.10 (122.25–151.34) |
| 2026-12-06 | `fe6b3b5` | warlock-at · `bf4a469`, annotated³ | 25,246 | 33.34 (29.50–71.11) | 631.06 (586.69–767.34) | 1,521.48 (1,432.20–1,679.97) |
| 2026-12-06 | `b1bb875` | warlock-at · `bf4a469`, annotated³ | 25,246 | 33.03 (29.06–46.13) | 674.84 (597.31–860.27) | 1,603.86 (1,456.35–1,806.83) |
| 2026-12-06 | `2d8053f` | point-demo · `d6a67b5`, annotated³ | 2,287 | 4.22 (3.79–5.21) | 71.49 (63.93–99.05) | 137.25 (126.78–153.15) |
| 2026-12-06 | `3ae19b2` | point-demo · `d6a67b5`, annotated³ | 2,287 | 4.09 (3.75–15.30) | 70.64 (63.90–81.18) | 130.65 (125.82–152.06) |
| 2026-12-06 | `2d8053f` | warlock-at · `bf4a469`, annotated³ | 25,246 | 32.38 (29.76–38.88) | 693.83 (592.12–807.05) | 1,600.19 (1,488.20–1,661.28) |
| 2026-12-06 | `3ae19b2` | warlock-at · `bf4a469`, annotated³ | 25,246 | 35.25 (30.74–49.21) | 730.67 (630.98–876.04) | 1,778.89 (1,641.80–2,106.10) |
| 2026-12-06 | `35d112e` | point-demo · `d6a67b5`, annotated³ | 2,287 | 3.85 (3.60–4.49) | 65.38 (61.25–82.17) | 126.26 (120.20–160.74) |
| 2026-12-06 | `c9db81e` | point-demo · `d6a67b5`, annotated³ | 2,287 | 4.13 (3.76–24.82) | 63.70 (62.05–85.65) | 127.03 (122.01–134.75) |
| 2026-12-06 | `35d112e` | warlock-at · `bf4a469`, annotated³ | 25,246 | 32.41 (28.65–43.19) | 638.63 (595.56–704.89) | 1,559.40 (1,465.45–1,635.34) |
| 2026-12-06 | `c9db81e` | warlock-at · `bf4a469`, annotated³ | 25,246 | 31.09 (28.94–34.55) | 658.31 (586.76–768.73) | 1,488.35 (1,410.36–1,680.88) |
| 2026-12-08 | `0ecad34` | point-demo · `d6a67b5`, annotated³ | 2,287 | 3.94 (3.68–5.99) | 66.95 (63.08–99.35) | 129.82 (123.30–165.76) |
| 2026-12-08 | `3f8a68f` | point-demo · `d6a67b5`, annotated³ | 2,287 | 3.97 (3.58–5.08) | 65.90 (61.56–72.14) | 128.82 (123.10–174.77) |
| 2026-12-08 | `0ecad34` | warlock-at · `bf4a469`, annotated³ | 25,246 | 33.76 (29.42–65.73) | 714.48 (609.89–756.86) | 1,556.08 (1,473.29–1,693.12) |
| 2026-12-08 | `3f8a68f` | warlock-at · `bf4a469`, annotated³ | 25,246 | 32.52 (29.60–42.27) | 658.08 (606.49–724.35) | 1,548.72 (1,477.93–1,696.85) |
| 2026-12-11 | `7b49b15` | point-demo · `7b49b15` | 2,360 | 10.28 (10.03–10.65) | 55.29 (53.94–56.99) | 81.56 (80.72–85.43) |
| 2026-12-11 | `3d9399b` | point-demo · `7b49b15` | 2,360 | 10.46 (10.18–11.11) | 54.77 (53.63–56.20) | 81.74 (81.39–84.85) |
| 2026-12-11 | `7b49b15` | warlock-at · `240c173` | 44,362 | 68.02 (65.12–72.10) | 518.80 (509.05–566.51) | 1961.41 (1931.59–1999.85) |
| 2026-12-11 | `3d9399b` | warlock-at · `240c173` | 44,362 | 69.35 (67.10–76.29) | 519.32 (512.84–624.28) | 1972.78 (1955.01–2003.77) |
| 2026-12-11 | `833a5a0` | point-demo · same source | 2,360 | 11.71 (11.25–12.45) | 58.16 (55.51–59.51) | 83.81 (82.59–88.66) |
| 2026-12-11 | `d824e87` | point-demo · same source | 2,360 | 11.73 (10.90–12.38) | 58.10 (55.97–98.00) | 84.40 (80.97–93.89) |
| 2026-12-11 | `d824e87` | warlock-at · `240c173` (alias spelling) | 44,362 | 69.49 (67.19–77.59) | 519.43 (514.02–580.76) | 1992.68 (1956.52–2032.87) |
| 2026-12-12 | `7a1e511` | point-demo · `7a1e511` | 2,360 | 3.82 (3.42–4.57) | 67.99 (64.64–100.24) | 140.93 (128.39–178.03) |
| 2026-12-12 | `3714f91` | point-demo · `7a1e511` | 2,360 | 3.70 (3.59–4.21) | 68.13 (64.14–82.38) | 143.33 (126.84–157.85) |
| 2026-12-14 | `a0582cc` | point-demo · `a0582cc` | 2,429 | 5.09 (4.52–42.26) | 85.41 (71.23–92.78) | 160.99 (137.12–174.73) |
| 2026-12-14 | `3c9be88` | point-demo · `a0582cc` | 2,429 | 5.08 (4.39–6.88) | 74.81 (68.10–97.12) | 145.01 (134.73–188.80) |
| 2026-12-17 | `e6e8792` | point-demo · `e6e8792` | 2,429 | 7.13 (5.71–10.67) | 110.90 (92.35–149.85) | 201.03 (177.91–285.29) |
| 2026-12-17 | `76f49ca` | point-demo · `e6e8792` | 2,429 | 6.34 (4.73–9.60) | 106.78 (86.14–131.05) | 197.81 (173.17–226.06) |
| 2026-12-17 | `3ddaf2b` | point-demo · `3ddaf2b` | 2,429 | 5.69 (4.50–7.94) | 88.65 (76.36–146.42) | 173.72 (155.65–225.33) |
| 2026-12-17 | `52c3f62` | point-demo · `3ddaf2b` | 2,429 | 5.80 (5.10–7.88) | 89.99 (83.71–145.62) | 175.45 (166.08–189.23) |
| 2026-12-17 | `a6d6f30` | point-demo · `a6d6f30` | 2,429 | 5.59 (4.65–6.67) | 89.46 (80.13–108.71) | 171.78 (151.84–216.03) |
| 2026-12-17 | `8ff9bb8` | point-demo · `a6d6f30` | 2,429 | 5.43 (4.62–6.65) | 91.10 (85.31–109.03) | 174.20 (162.54–194.92) |
| 2026-12-17 | `526b6cc` | point-demo · `526b6cc` | 2,429 | 4.72 (4.24–38.08) | 81.66 (66.99–116.01) | 137.39 (128.95–162.13) |
| 2026-12-17 | `12349e9` | point-demo · `526b6cc` | 2,429 | 5.34 (4.13–14.77) | 75.82 (67.32–82.38) | 147.29 (134.49–200.96) |

In the initial baseline on Warlock, GCC took 20.1× the At stage time for a debug object and 53.1× for a release object.

The December baseline used Debian 13 on x86-64 (AMD EPYC 9V74) with GCC 14.2.0. Meson built the At compiler itself in release mode (`-O3`). Warlock used the At bindings pinned in its `ap.lock` and native headers from Flecs 4.2.0, SDL 3.2.10, and SDL_ttf 3.2.2.

The reflection comparison keeps both inputs fixed. The Warlock translation units match byte for byte after normalizing the compiler checkout directory in the C `#line` directives. As a check on host variation, 40 paired front-end runs alternated which compiler ran first after two warm-up pairs. Their median new-minus-old difference was −0.57 ms, compared with +1.94 ms between the independently sampled medians above. The measurements do not establish a consistent direction for that small difference.

¹ To measure the cost of using reflection, both game builds use the dependency revisions from `5a96f92` (Flecs `084f624`, SDL `f8acd92`) and the same source path. Five individual component writes became two calls with distinct structure shapes. Specialization added 59 generated C lines (0.24%). The table measures compilation. Game frame time was outside this experiment.

² Both release compilers read the same temporary copies of the pinned sources and dependencies. Callables that require an explicit result under the new rule used their previously inferred types. The generated C matched byte for byte on each workload. Across 40 additional paired runs with alternating compiler order, the median front-end difference was +0.11 ms for point-demo and −0.24 ms for Warlock.

³ Both release compilers read the same pinned sources and bindings with explicit declarations for their existing failure contracts. Generated C matched byte for byte after normalizing compiler paths in line directives. Across 40 additional paired runs in alternating order, the median change in At-to-C time was +0.29 ms for point-demo and −3.64 ms for Warlock.

⁴ The directory-entry rename compares the point demo at `acaf6cf` with the same sources moved from `geometry/index.at` to `geometry/root.at`. The generated C stayed at 2,360 lines; the At-to-C medians were 3.99 ms before and 3.97 ms after.

⁵ Measured on arm64 macOS with Apple Clang 21, so these rows are not comparable with the Linux rows below them. Both compilers emitted identical C after normalizing library checkout paths in line directives. The change affects the driver after native compilation.

⁶ Measured on arm64 macOS with Apple Clang 21, Flecs 4.2.0, SDL 3.4.20, SDL_ttf 3.2.2 and Box2D 3.1.1 headers. These are single baselines, not a comparison between compilers.

For argument-count overloads (`ac11076`), the fixed Warlock workload emitted identical C after normalizing the compiler checkout in line directives. The median new-minus-old difference was +0.22 ms across 40 paired front-end runs in alternating order after two warm-up pairs.

For same-count overloads (`4b3691f`), the baseline and new compiler built the same pinned sources. These workloads measure the cost to existing code. On Warlock, the independent front-end medians differed by 5.14 ms. Alternating the compilers for 40 pairs gave a median paired difference of +0.23 ms. Both emitted byte-identical C for Warlock.

For unified declarations (`51fe113`), the baseline is the compiler immediately after reverting both overload changes. The Warlock comparison uses the same game revision and dependency lock in both runs. The new compiler reads copies of the game and bindings with the declaration spellings updated. After normalizing checkout paths, the generated C differs only in the wording of the enum bounds diagnostic. In 40 paired Warlock runs with alternating order, the median front-end difference was +0.20 ms.

For inline single-case handlers (`90dda5d`), both compilers read the same point demo and Warlock sources. The Warlock front-end median went from 31.11 ms to 30.87 ms across the two samples. Both produced 25,244 lines of C.

For grouped exception handlers (`d71077a`), both compilers emitted byte-identical C on the two pinned workloads. Across 40 paired runs in alternating order, the median At-to-C change was +0.04 ms for point-demo and −0.36 ms for Warlock. In a separate comparison on Warlock `c70548e`, grouping four identical wrapper arms reduced the generated C from 44,252 to 44,207 lines.

With exception unions (`93c0e6f`), both pinned workloads emitted byte-identical C with either compiler. Across 40 paired runs, the median change in At-to-C time was −0.06 ms for point-demo and +0.14 ms for Warlock.

## What the clock covers

The runner discards one warm-up for each stage. Each measured iteration starts a fresh At process, resolves imports, checks the program, and writes C to disk. At’s `--emit-c` driver expects its backend to create an output file, so the runner supplies a shell stub that creates an empty placeholder. The At time includes that handoff and publication of the C file.

The runner then invokes the real C compiler twice on that file, once with `-std=c11 -O0 -g -c` and once with `-std=c11 -O2 -g0 -c`. Both stop at the object file. Linking, package installation, SDK flag discovery, and building At itself are outside the measurements. [Timing runner](tools/time-compile.py)

For the project alias resolver (`52c91a1`), both compilers used the same pinned workloads. Warlock's emitted C matched byte-for-byte after normalizing the path to the compiler checkout. Across 40 additional paired front-end runs in alternating order, the median new-minus-old difference was −1.39 ms.

For the `U64` constant-folding fix (`b1bb875`), the two compilers emitted identical C on both workloads after normalizing the library checkout paths in line directives.

For the import resolver comparison (`2d8053f` and `3ae19b2`), the new compiler read copies of the pinned workloads with only their imports migrated. Both compilers used GCC 14.2.0 with the same SDKs and object flags.

For single-indent continuations (`3714f91`), both release compilers read the same point-demo source and emitted 2,360 lines of C. Warlock was not used as a performance data point; it remains an in-flight compile regression workload.

For parameter reflection (`a313124`), both compilers emitted identical C (86,002 bytes). A follow-up alternating execution order over 62 warm runs per compiler measured 4.93 and 5.05 ms median At-to-C times. In separate instrumented builds, median body resolution and specialization took 0.241 and 0.237 ms respectively.

For optional exception messages (`d513305`), both release compilers emitted identical C (85,471 bytes) for the point demo on x86-64 Linux with GCC 14.2.0. This workload has no exception with a supported `message` field, so it checks the cost of compiling unaffected programs. The timing ranges overlap.

For single-arm shorthands (`2016cd0`), the release compilers produced byte-identical C (85,565 bytes) for the unchanged point demo on x86-64 Linux with GCC 14.2.0. The separate exception tests also compare the C emitted for the expanded and compact spellings of all four handlers.

## Repeat the measurements

From a checkout containing this document, build a release compiler and run the bundled example. Python 3 measures both stages with a monotonic clock.

```sh
export CC=gcc
unset CPPFLAGS
meson setup build-bench --buildtype=release
meson compile -C build-bench atc
compiler_repo=$(pwd)
python3 tools/time-compile.py ./build-bench/atc examples/point-demo/src/main.at
```

### Pinned Warlock workload

[tools/time-warlock.py](tools/time-warlock.py) records the Warlock revision and refuses any other checkout. That revision's `ap.lock` pins the bindings (Flecs `e6fdae9`, SDL3 `2de880d`, Box2D `46be495`). Install `ap` and the native SDKs [listed by Warlock](https://github.com/phiblade/warlock#run), and set `PKG_CONFIG_PATH` so that Box2D 3.1.1 is selected.

```sh
git clone https://github.com/phiblade/warlock.git build-warlock
git -C build-warlock checkout 007823077d0a19c712db55bfe18d5e89052c7f4e
(cd build-warlock && ap install)
python3 tools/time-warlock.py ./build-bench/atc build-warlock
```

Run it with the compiler from before the change and again with the new one, against the same checkout.

If a language change stops the pinned revision from compiling, migrate Warlock and its bindings, then update the revision in the script and here. Measure the old compiler on the old revision and the new compiler on the migrated one. Record both rows and say that the workload changed. Add a fresh baseline for later comparisons.

The runner can also time an older compiler when you pass its executable as the first argument. Append point-demo rows when remeasuring. To compare compiler revisions, keep the workload checkout, host, native compiler, and flags fixed. Record changes to those conditions alongside the new rows.

The December 11 alias-keyword comparison used arm64 macOS, Apple Clang 21, and release At builds. Warlock used the bindings pinned at `240c173` with Flecs 4.2.0, SDL 3.4.20, SDL_ttf 3.2.2, and Box2D 3.1.1 headers. The after inputs changed only the type-alias spelling in the workloads, bundled library, and pinned binding sources. Generated C line counts stayed the same.

The value-alias comparison used the same host, C flags, and alias-spelling inputs as the preceding keyword change. Its Warlock baseline is the `3d9399b` row; Point Demo was rerun back-to-back with both compilers. Neither workload uses the new value-alias feature.

## Compiler changes

The standard compiler check pairs the test suite with a point-demo release benchmark. Changes to parsing, resolution, specialization or C emission also need the pinned Warlock workload. Meson can run the bundled workload directly. Its benchmark log includes the three medians and generated line count.

```sh
meson test -C build-bench --benchmark --verbose
```

For a phase breakdown, build a separate compiler with timing enabled. Each compilation reports elapsed monotonic wall time per phase on standard error. The native backend line includes linking when the normal driver links an executable. The table above measures only object generation for its native columns. A default compiler build compiles out the timing calls.

```sh
meson setup build-timing --buildtype=release -Dphase_timings=true
meson compile -C build-timing atc
build-timing/atc examples/point-demo/src/main.at -o build-timing/demo
```

## Enum associated-value spelling, December 11

Release At on arm64 macOS with Apple Clang 21. Before and after used the same workload revisions and C flags. Point Demo changed only the associated-value spelling in the after input. Warlock and its pinned bindings use the alias spelling and root.at convention required by both compilers; they do not use the replaced enum syntax. Warlock used Box2D 3.1.1 headers. Times are medians in milliseconds, with warm-run ranges; no linking.

| Revision | Workload | Generated C lines | At → C | C → debug object | C → release object |
| --- | --- | ---: | ---: | ---: | ---: |
| `cd405ab` | Point Demo from `cd405ab` | 2,360 | 11.60 (11.17–12.95) | 65.11 (58.83–78.80) | 90.54 (84.98–111.09) |
| `72ca81a` | Point Demo from `cd405ab` | 2,360 | 11.86 (10.45–12.41) | 62.48 (59.79–63.65) | 89.47 (87.85–90.67) |
| `cd405ab` | Warlock `240c173` with locked bindings | 44,362 | 70.57 (67.11–159.28) | 552.09 (510.13–621.96) | 2051.02 (1945.02–2778.97) |
| `72ca81a` | Warlock `240c173` with locked bindings | 44,362 | 68.11 (65.05–70.30) | 518.94 (511.33–542.06) | 1956.11 (1941.68–1969.14) |

## Configured module references, December 11

Release At on arm64 macOS with Apple Clang 21. The Point Demo rows compare the same compiler and original workload `2c59fe0`, with the same package arguments. In the configured version the demo source files replace import statements with qualified references and the geometry root explicitly aliases the same declarations. Both versions build and run through `ap build --release`. Bundled library internals are unchanged.

Warlock uses the same pinned inputs on both revisions, with the already-landed alias and root.at spellings applied to the game and locked bindings. It measures the effect on unchanged explicit imports, not a dollar-reference Warlock migration. Native objects used Box2D 3.1.1 headers. Times are milliseconds, no linking. In 30 extra front-end-only Point Demo pairs alternating execution order, the import and dollar medians were 11.36 ms and 12.69 ms; the median paired change was +1.30 ms.

| Revision | Workload | Generated C lines | At → C | C → debug object | C → release object |
| --- | --- | ---: | ---: | ---: | ---: |
| `e42b133` | Point Demo, import declarations | 2,360 | 11.77 (11.13–12.19) | 57.21 (54.72–60.91) | 84.05 (81.62–87.49) |
| `e42b133` | Point Demo, configured references | 2,360 | 12.91 (12.48–13.44) | 58.22 (55.84–58.92) | 83.71 (81.34–85.50) |
| `2c59fe0` | Warlock `240c173`, unchanged imports | 44,362 | 70.01 (67.43–76.96) | 519.24 (511.56–525.69) | 1979.27 (1947.09–2094.73) |
| `e42b133` | Warlock `240c173`, unchanged imports | 44,362 | 68.56 (65.60–72.16) | 515.37 (506.18–525.60) | 1955.09 (1938.18–1985.77) |

## Implicit local paths, December 11

Release At on arm64 macOS with Apple Clang 21. Point Demo uses the same migrated input as the configured-reference comparison, with references inside the demo shortened to sibling/descendant paths in the new form. Bundled dependencies still use the dollar prefix at the call sites and their internals still use legacy imports. Both migrated variants built and ran through `ap build --release`. Native front-end and object timings exclude linking.

Across 30 additional interleaved front-end runs per variant on the new compiler, the medians were 11.72 ms for original imports, 12.82 ms for configured references, and 12.08 ms for local paths. The median paired local-minus-import difference was +0.07 ms. The pinned, unchanged-legacy Warlock comparison covers the effect on the existing path, not a full Warlock migration.

| Revision | Workload | Generated C lines | At → C | C → debug object | C → release object |
| --- | --- | ---: | ---: | ---: | ---: |
| `696a3a6` | Point Demo, configured references | 2,360 | 12.94 (12.06–14.12) | 58.11 (56.09–60.67) | 85.00 (80.09–89.53) |
| `737439d` | Point Demo, configured references | 2,360 | 13.01 (12.32–13.75) | 58.01 (55.38–59.66) | 84.22 (83.09–85.74) |
| `737439d` | Point Demo, local paths and bundled dollar references | 2,360 | 12.30 (11.47–12.89) | 56.75 (55.94–59.01) | 84.35 (80.60–88.19) |
| `696a3a6` | Warlock `240c173`, unchanged imports | 44,362 | 69.83 (68.72–73.13) | 523.49 (516.42–556.73) | 1980.51 (1953.86–2003.05) |
| `737439d` | Warlock `240c173`, unchanged imports | 44,362 | 69.31 (67.82–70.48) | 517.77 (513.43–538.65) | 1970.36 (1944.93–2048.93) |

## Explicit directory aliases, December 11

Release At on arm64 macOS with Apple Clang 21. The Point Demo uses the local
paths variant above. Warlock is pinned to `240c173` with the same locked
bindings and Box2D 3.1.1 headers. The one-alias variant replaces only
`import systems.operations` and its call with
`$systems.operations.install(world)` in `src/setup/world.at`. Both variants
emit the same number of C lines. Native stages exclude linking.

On the new compiler, 30 alternating front-end pairs on Warlock gave medians
of 67.28 ms for the original and 67.08 ms with one alias; the paired median
difference was +0.10 ms. This measures one call-site migration, not an
import-free Warlock or the package manager's build time.

| Revision | Workload | Generated C lines | At → C | C → debug object | C → release object |
| --- | --- | ---: | ---: | ---: | ---: |
| `0f7ea09` | Point Demo, local paths | 2,360 | 13.73 (11.09–18.35) | 69.19 (61.66–72.67) | 96.18 (87.98–103.98) |
| Directory aliases | Point Demo, unchanged | 2,360 | 13.09 (10.72–22.05) | 67.94 (64.22–79.57) | 96.49 (90.90–107.45) |
| `0f7ea09` | Warlock, unchanged imports | 44,362 | 67.69 (66.37–72.81) | 568.86 (562.36–578.64) | 1988.12 (1966.30–2003.86) |
| Directory aliases | Warlock, unchanged imports | 44,362 | 68.69 (67.13–75.58) | 573.50 (568.93–586.60) | 1994.06 (1952.73–2003.60) |
| Directory aliases | Warlock, one directory alias | 44,362 | 68.62 (66.06–77.25) | 569.98 (556.94–575.33) | 1979.61 (1972.19–2002.85) |

## Ordinary allocation functions, December 11

Release At builds on arm64 macOS with Apple Clang, eleven measured runs per stage, no linking. The baseline is compiler `32058e2` with the same C-library declarations as the candidate so both build identical inputs. Point Demo uses the migrated example. The Warlock fixture uses `a7fb623` with local allocation-only adaptations in Warlock and its pinned Flecs binding; the same fixture, SDKs and flags were used on both sides. These are compiler-only comparisons, not a benchmark of the allocation migration.

| Compiler | Workload | Generated C lines | At → C (ms) | C → debug object (ms) | C → release object (ms) |
| --- | --- | ---: | ---: | ---: | ---: |
| Baseline | Point Demo | 2,433 | 12.45 | 62.30 | 88.53 |
| Ordinary allocation | Point Demo | 2,433 | 12.01 | 61.25 | 89.75 |
| Baseline | Warlock | 44,513 | 73.74 | 517.37 | 1965.61 |
| Ordinary allocation | Warlock | 44,513 | 72.15 | 519.59 | 1977.39 |

## Generic functions

Paired release compiler builds on arm64 macOS with Apple Clang. Eleven measured runs per configuration, alternating order after one warm-up; native object timings exclude linking. Both compilers used the same Point Demo and Warlock sources (Warlock `7b51a1c`, Flecs `7ac051a`, unchanged SDL3 and Box2D pins).

| Compiler | Workload | Generated C lines | At to C (ms) | C to debug object (ms) | C to release object (ms) |
| --- | --- | ---: | ---: | ---: | ---: |
| `5f15f53` | Point Demo | 2,429 | 12.22 | 61.17 | 88.57 |
| Generic functions | Point Demo | 2,429 | 11.92 | 62.51 | 87.97 |
| `5f15f53` | Warlock | 44,554 | 80.62 | 564.61 | 2037.70 |
| Generic functions | Warlock | 44,554 | 80.59 | 569.40 | 2047.12 |

## Exact module-file aliases

Paired release builds on arm64 macOS with Apple Clang, eleven timed iterations
after warm-up and no linking. The same Point Demo and import-free Warlock
(`e5af000`, unchanged dependency pins) source trees and flags were used before
and after. This measures the compiler change, not the later Warlock manifest
and call-site changes.

| Compiler | Workload | Generated C lines | At to C (ms) | C to debug object (ms) | C to release object (ms) |
| --- | --- | ---: | ---: | ---: | ---: |
| `074337e` | Point Demo | 2,429 | 11.87 | 60.33 | 87.73 |
| File aliases | Point Demo | 2,429 | 11.98 | 60.65 | 88.01 |
| `074337e` | Warlock | 44,559 | 79.12 | 549.58 | 1985.81 |
| File aliases | Warlock | 44,559 | 81.19 | 551.81 | 1997.96 |

## Slices

Release compiler builds on arm64 macOS with Apple Clang 21, using the bundled point demo and the pinned Warlock workload (`0078230`). Medians of eleven measured runs, with linking excluded. Neither workload uses slices, and both compilers generate the same C apart from the library paths in `#line` directives, so the native differences are timing noise.

| Compiler | Workload | Generated C lines | At to C (ms) | C to debug object (ms) | C to release object (ms) |
| --- | --- | ---: | ---: | ---: | ---: |
| `128a034` | Point Demo | 2,449 | 10.10 | 50.63 | 75.28 |
| Slices | Point Demo | 2,449 | 10.30 | 53.47 | 76.31 |
| `128a034` | Warlock | 46,610 | 76.40 | 437.31 | 1662.82 |
| Slices | Warlock | 46,610 | 76.64 | 453.99 | 1651.46 |

## Constant bounds in module initializers

Same machine, workloads and method as [Slices](#slices). Generated line counts are unchanged.

| Compiler | Workload | Generated C lines | At to C (ms) | C to debug object (ms) | C to release object (ms) |
| --- | --- | ---: | ---: | ---: | ---: |
| `c3608ae` | Point Demo | 2,449 | 10.23 | 50.90 | 74.32 |
| Constant bounds | Point Demo | 2,449 | 11.48 | 55.31 | 80.19 |
| `c3608ae` | Warlock | 46,610 | 75.19 | 447.30 | 1651.93 |
| Constant bounds | Warlock | 46,610 | 72.84 | 436.73 | 1623.12 |

## `elif`, `break` and `continue`

Same machine, workloads and method as [Slices](#slices). The Warlock C is identical apart from the library paths in `#line`, so the differences in C compile time are noise from the later run. Alternating the two compilers over 30 runs gave At-to-C medians of 80.45 ms before and 81.57 ms after on Warlock.

| Compiler | Workload | Generated C lines | At to C (ms) | C to debug object (ms) | C to release object (ms) |
| --- | --- | ---: | ---: | ---: | ---: |
| `d19f862` | Point Demo | 2,449 | 10.49 | 51.56 | 75.56 |
| Loop control | Point Demo | 2,449 | 13.71 | 60.73 | 87.83 |
| `d19f862` | Warlock | 46,610 | 77.07 | 454.51 | 1707.04 |
| Loop control | Warlock | 46,610 | 85.85 | 502.00 | 1869.47 |

## Test blocks and assertions

Same machine, workloads and method as [Slices](#slices), compared with the compiler before loop control. Neither workload uses the new syntax, and the Warlock C is identical apart from the library paths in `#line`. Alternating the two compilers over 30 runs gave At-to-C medians of 75.68 ms before and 75.89 ms after on Warlock.

| Compiler | Workload | Generated C lines | At to C (ms) | C to debug object (ms) | C to release object (ms) |
| --- | --- | ---: | ---: | ---: | ---: |
| `d19f862` | Point Demo | 2,449 | 11.61 | 55.66 | 82.90 |
| Tests | Point Demo | 2,449 | 13.04 | 56.97 | 82.60 |
| `d19f862` | Warlock | 46,610 | 80.28 | 479.43 | 1758.00 |
| Tests | Warlock | 46,610 | 83.40 | 492.17 | 1817.06 |

## Variadic arguments

Same machine, workloads and method as [Slices](#slices), compared with the compiler before loop control and tests. Neither workload uses the new syntax. The generated C is 12 lines longer because `stdio` now declares six variadic functions, each checked against the header. Alternating the two compilers over 30 runs gave At-to-C medians of 81.56 ms before and 81.98 ms after on Warlock.

| Compiler | Workload | Generated C lines | At to C (ms) | C to debug object (ms) | C to release object (ms) |
| --- | --- | ---: | ---: | ---: | ---: |
| `d19f862` | Point Demo | 2,449 | 11.02 | 53.48 | 78.17 |
| Variadic | Point Demo | 2,461 | 10.90 | 52.93 | 77.32 |
| `d19f862` | Warlock | 46,610 | 76.93 | 466.73 | 1735.97 |
| Variadic | Warlock | 46,622 | 78.63 | 462.85 | 1731.95 |

## Member defaults

Same machine and method as [Slices](#slices). Neither workload declares a default, and the generated Warlock C is identical apart from the library paths in `#line`.

| Compiler | Workload | Generated C lines | At to C (ms) | C to debug object (ms) | C to release object (ms) |
| --- | --- | ---: | ---: | ---: | ---: |
| `077f7fe` | Point Demo | 2,461 | 9.77 | 49.80 | 72.51 |
| Member defaults | Point Demo | 2,461 | 9.89 | 51.18 | 73.41 |
| `077f7fe` | Warlock | 46,622 | 72.47 | 446.67 | 1661.42 |
| Member defaults | Warlock | 46,622 | 71.04 | 442.23 | 1659.20 |

## Compiler hardening

Same machine and method as [Slices](#slices). The Warlock C has the same number of lines. It differs in 156 of them, where `!` now applies to a parenthesized condition.

| Compiler | Workload | Generated C lines | At to C (ms) | C to debug object (ms) | C to release object (ms) |
| --- | --- | ---: | ---: | ---: | ---: |
| `077f7fe` | Point Demo | 2,461 | 10.08 | 51.53 | 74.70 |
| Hardened | Point Demo | 2,461 | 9.62 | 48.91 | 71.06 |
| `077f7fe` | Warlock | 46,622 | 71.02 | 447.63 | 1622.07 |
| Hardened | Warlock | 46,622 | 68.78 | 431.55 | 1607.21 |

## Import suggestion

Same machine and method as [Slices](#slices). The machine was busy with other work (load average about 7), so the runs are noisier than usual. Three alternating Point Demo pairs gave At-to-C medians of 10.13, 11.34 and 13.49 ms before and 11.71, 10.74 and 10.42 ms after. The middle pair is shown. The Warlock C is identical apart from `#line` directives.

| Compiler | Workload | Generated C lines | At to C (ms) | C to debug object (ms) | C to release object (ms) |
| --- | --- | ---: | ---: | ---: | ---: |
| `2d9f46d` | Point Demo | 2,461 | 11.34 | 54.69 | 79.49 |
| Import suggestion | Point Demo | 2,461 | 10.74 | 52.55 | 76.84 |
| `2d9f46d` | Warlock | 46,622 | 78.93 | 473.88 | 1780.86 |
| Import suggestion | Warlock | 46,622 | 77.04 | 445.27 | 1674.44 |

## Import brace message

Same machine and method as [Slices](#slices). The machine was under load (load average about 5), so small differences are noise. The Warlock C is identical apart from `#line` directives.

| Compiler | Workload | Generated C lines | At to C (ms) | C to debug object (ms) | C to release object (ms) |
| --- | --- | ---: | ---: | ---: | ---: |
| `7192750` | Point Demo | 2,461 | 11.33 | 53.66 | 79.94 |
| Brace message | Point Demo | 2,461 | 11.88 | 56.07 | 80.53 |
| `7192750` | Warlock | 46,622 | 79.23 | 484.50 | 1810.94 |
| Brace message | Warlock | 46,622 | 78.34 | 481.02 | 1762.89 |

## Callbacks with fewer failures

Same machine and method as [Slices](#slices), with a load average of about 3. Two alternating Point Demo pairs are noise apart; the second is shown. The single Warlock pair showed a slower front end, so 60 more alternating At-to-C runs of each compiler followed: medians of 73.00 ms before and 70.95 ms after. The Warlock C is identical apart from `#line` directives.

| Compiler | Workload | Generated C lines | At to C (ms) | C to debug object (ms) | C to release object (ms) |
| --- | --- | ---: | ---: | ---: | ---: |
| `0e924c8` | Point Demo | 2,461 | 10.62 | 50.11 | 73.65 |
| Fewer failures | Point Demo | 2,461 | 10.70 | 50.08 | 73.22 |
| `0e924c8` | Warlock | 46,622 | 71.04 | 445.24 | 1671.55 |
| Fewer failures | Warlock | 46,622 | 74.79 | 440.15 | 1678.22 |
