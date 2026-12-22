# UE5 渲染向 TA 作品集 · 统一实测数据口径汇总（2026-12-22）

所有数据 100% 来自本机 **RTX 4060 Laptop GPU（8 GB GDDR6，DX12 SM6，1920×1080 输出）** 实测日志与 JSON 文件，供简历、面试与作品集网站核对使用。

## 1. 综合主片与站点容量

| 指标 | 实测值 | 来源 |
|---|---|---|
| 主片文件 | `Docs/HeroReel/hero_reel_showcase.mp4` / 站点 `assets/hero-reel.mp4` | `Scripts/build_hero_reel.py` |
| 时长 / 帧率 / 分辨率 | `54.00 s` / `24 fps`（1296 帧） / `1920×1080` | `ffprobe` |
| 编码 / 音频 | H.264 `high@4.1` `yuv420p` (`+faststart`) / AAC 48 kHz 立体声 96 kbps | `ffprobe` |
| 主片体积 | **`12.70 MB`**（13,319,825 bytes，≤ 15.0 MB） | 文件属性 |
| 整站发布目录总体积 | **`19.20 MB`**（≤ 35.0 MB） | `Scripts/export_site_assets.py` |

## 2. 代码规模（非空行口径）

| 工程 | 范围 | 文件数 | 非空行数 |
|---|---|---|---|
| **DormCampus（UE 5.4 毕设底座）** | `Source/DormCampus/`（含 39 测试文件 13,548 行） | 163 | **62,945** |
| **Work1（UE 5.9 渲染专题）** | `Source/` + `Plugins/TacticalScanPass/`（`.h/.cpp/.usf/.cs`） | 71 | **11,652** |
| **合计** | — | 234 | **74,597** |

## 3. 作品 1：动态气象与 Substrate 环境材质（UE 5.9）

| 材质实例 | High PS | Medium PS | Low PS | High → Med 纹理采样 |
|---|---|---|---|---|
| `MI_Wall_AncientStone_Triplanar` | `512` | `480` | `400` | `15 → 9`（**-40%**）→ `7` |
| `MI_Ground_RainAlley_HeightBlend` | `526` | `519` | `452` | `12 → 12 → 12` |
| `MI_Wall_DarkBrick`（及同类） | `468` | `461` | `394` | `4 → 4 → 4` |

- 关键修复：UE 5.9 `EMaterialQualityLevel` 枚举值非单调（`Low=0, High=1, Medium=2, Epic=3`，`SceneTypes.h:130-137`）。
- 单机位参考 GPU 耗时（1080p）：`11.1 – 13.5 ms`（来源：`Docs/Work1/runtime_perf.json`）。

## 4. 作品 2：`TacticalScanPass` C++ SVE + RDG + HLSL（UE 5.9）

来源：`Docs/Work2/work2_ab_metrics.json`

| 指标 | 100% 1080p | TSR 67% 动态分辨率 |
|---|---|---|
| C++ RDG SVE (`TacticalScanPass.Composite`) | **`0.128 ms`** | **`0.141 ms`**（较 PPM 快 **6.6%**） |
| 后处理材质 `M_PP_TacticalScan`（PS=186 / VS=147） | `0.110 ms` | `0.151 ms` |
| 像素级一致性（RDG vs PPM） | `PSNR 20.31 dB / SSIM 0.7773 / MAE 10.719` | `SSIM 0.3525`（PPM 未适配动态分辨率偏移） |
| 100% vs TSR 67% 自一致性（RDG） | — | `PSNR 17.82 dB / SSIM 0.7074` |

## 5. 作品 3：GPU 帧剖析、MegaLights 与双门禁（UE 5.9）

来源：`Docs/Work3/dual_gate_report.json`

### 四档 6 机位均值（`1920×1080` 输出）

| 档位 | GPU 均耗 | 等效 FPS | 相对基线降幅 | VRAM 流送 | SSIM vs High |
|---|---|---|---|---|---|
| `Baseline_Unoptimized` (100%) | `40.99 ms` | `24 FPS` | — | `327.1 MB` | `0.5215` |
| `High` (TSR 75%) | **`11.95 ms`** | **`84 FPS`** | **`-70.8%`** | `335.4 MB` | `1.0000` |
| `Mid` (TSR 67%) | **`9.35 ms`** | **`107 FPS`** | **`-77.2%`** | `187.4 MB` | **`0.8005`** |
| `Low` (TSR 58%) | **`7.05 ms`** | **`142 FPS`** | **`-82.8%`** | `150.4 MB` | `0.4980`（WARN） |

### 专项对比实验

- **15 盏重叠投影暖光源（`ShowcaseCam_06`, 100% 1080p）**：
  - 传统 VSM：`26.40 ms`（`ShadowDepths 1.730 ms`, VRAM `301.7 MB`）
  - **UE 5.9 MegaLights**：**`19.76 ms`**（**-25.1% / -6.63 ms**，`ShadowDepths 0.509 ms` **-70.6%**，MegaLights 主 Pass `4.681 ms`，VRAM `305.4 MB` 仅 `+3.7 MB`）
- **VSM 缓存页失效验证（`ShowcaseCam_04`，WPO 禁用距离 0 vs 1800 cm）**：
  - `ShadowDepths`：`1.528 → 1.329 ms`（**-13.0%**）
- **双门禁总计**：**`7 PASS / 1 WARN`**（`G8 TacticalScanPass = 0.142 ms`；`G6 Low SSIM 0.498 WARN` 为关闭 Lumen GI 的预期边界）。
