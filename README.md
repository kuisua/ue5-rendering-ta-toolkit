# UE5 Rendering TA Toolkit (`TacticalScanPass` + Dual-Gate Profiler)

**Unreal Engine 5.9 C++ `FSceneViewExtension` + RDG + HLSL 插件 & 零耦合画质/性能双门禁工具集**

> **资产隔离声明**：本仓库**仅包含纯自研 C++ 源码、HLSL 着色器（`.usf`）、Python 自动化门禁脚本与本机实测 JSON/对比图**，不包含任何 `.uasset` / `.umap` / 扫描材质 / 音频等第三方或商业资产，可安全用于开源审阅与直接集成。

---

## 目录结构

```text
ue5-rendering-ta-toolkit/
├── Plugins/
│   └── TacticalScanPass/              # 独立可加载 UE 5.9 渲染插件（零第三方资产）
│       ├── TacticalScanPass.uplugin   # LoadingPhase: PostConfigInit
│       ├── Shaders/Private/
│       │   └── TacticalScan.usf       # FTacticalScanPS：深度/法线重建、Sobel 描边、Stencil 高亮
│       └── Source/TacticalScanPass/   # FSceneViewExtensionBase + RDG + WorldSubsystem
├── Tools/
│   └── DualGate/
│       ├── run_dual_gate.py           # 零耦合画质 + GPU 性能双门禁分析脚本（Pillow + numpy）
│       ├── reference/                 # Work3PerfGateSubsystem.{h,cpp} 参考集成源码
│       └── sample_data/               # 脱敏后的本机 RTX 4060 Laptop 实测 JSON 样例
└── Docs/
    ├── metrics_summary.md             # 统一实测数据口径汇总表
    └── assets/                        # 压缩对比图与仪表盘
```

---

## 1. `TacticalScanPass`（C++ SVE + RDG + HLSL 插件）

### 技术架构
- **注入点**：继承 `FSceneViewExtensionBase`，默认在 `EPostProcessingPass::MotionBlur`（Post-TSR、Pre-Bloom 线性 HDR）注入全屏 Pass `FTacticalScanPS`；可通过 CVar `r.TacticalScan.PassLocation` 切换对比 Pre-TSR 位置。
- **Substrate 兼容**：使用 `SubstratePublic_GetWorldNormal(PixelCoord)`，同时兼容 `Blendable`（`Format=0`）与 `Adaptive`（`Format=1`）GBuffer。
- **动态分辨率零偏移**：基于 `FScreenPassTextureViewportParameters` 自动映射 TSR 动态分辨率下的 UV 缩放，避免 `SceneColor` / `CustomDepth` 采样错位。
- **语义描边与高亮**：通过 `CustomStencil` 区分三类交互目标（`1=灯笼金`、`2=宝箱翠`、`3=火盆红`），支持 `Composite` 与 `EdgeMaskOnly` 调试视图实时切换。
- **已验证编译**：通过 UE 5.9 `Work1Editor` 与非编辑器 Runtime `Win64 Development` 双端 0 错误编译。

### 实测性能与 A/B 对比（RTX 4060 Laptop · DX12 SM6 · 1920×1080）

| 指标 | 100% 1080p | TSR 67% 动态分辨率 |
|---|---|---|
| C++ RDG SVE (`TacticalScanPass.Composite`) | **`0.128 ms`** | **`0.141 ms`**（较 PPM 快 **6.6%**） |
| 后处理材质 `M_PP_TacticalScan`（PS=186 / VS=147） | `0.110 ms` | `0.151 ms` |
| RDG vs PPM 像素一致性 | `PSNR 20.31 dB / SSIM 0.7773` | `SSIM 0.3525`（PPM 出现视口偏移） |

![TacticalScanPass 脉冲扩散序列](Docs/assets/w2-pulse-strip.jpg)
![TSR 67% 动态分辨率视口对齐实测](Docs/assets/w2-tsr-align.jpg)

### 快速集成
1. 将 `Plugins/TacticalScanPass/` 整个目录拷贝到你的 **UE 5.9** 工程 `Plugins/` 下；
2. 重新生成工程文件并编译；
3. 在代码中获取 `UTacticalScanSubsystem` 调用 `TriggerScanPulseFromActiveView()`、`TriggerScanPulse(OriginWS, DurationSec)` 或 `SetScanFrozenState(...)`；
4. 运行时调试命令：`r.TacticalScan.PassLocation 0`（Post-TSR HDR，默认）/ `1`（AfterDOF Pre-TSR）。

---

## 2. 零耦合“画质 + 性能”双门禁工具（`Tools/DualGate/run_dual_gate.py`）

- **零外部重依赖**：仅需 Python 3.10+、`Pillow` 与 `numpy`（无需 `matplotlib` / `cv2` / `skimage`）。
- **双维度门禁**：自动解析 UE 5.9 `ProfileGPU` 日志中的 **Graphics 主队列**（通过选取最大 `<root>` 表，避免漏计 AsyncCompute 分表之外的主 Pass），结合直方图统计（过曝% / 死黑% / 动态范围 / 色偏）与相对 `High` 档的 `SSIM / PSNR / MAE`，输出结构化 `dual_gate_report.json` 与 5 张工程看板图。
- **跨工程可配置 CLI**：支持 `--ue-editor`（或环境变量 `UE_EDITOR_EXE`）、`--project`、`--map`、`--work-dir`、`--log`、`--capture`。

### 实测优化与双门禁结果（RTX 4060 Laptop · 6 机位均值 · 1080p 输出）

| 档位 | GPU 均耗 | 等效 FPS | 相对基线降幅 | VRAM 流送 | SSIM vs High |
|---|---|---|---|---|---|
| `Baseline_Unoptimized` (100%) | `40.99 ms` | `24 FPS` | — | `327.1 MB` | `0.5215` |
| `High` (TSR 75%) | **`11.95 ms`** | **`84 FPS`** | **`-70.8%`** | `335.4 MB` | `1.0000` |
| `Mid` (TSR 67%) | **`9.35 ms`** | **`107 FPS`** | **`-77.2%`** | `187.4 MB` | **`0.8005`** |
| `Low` (TSR 58%) | **`7.05 ms`** | **`142 FPS`** | **`-82.8%`** | `150.4 MB` | `0.4980`（WARN） |

- **15 盏重叠投影暖光源（UE 5.9 MegaLights vs 传统 VSM）**：`26.40 → 19.76 ms`（**-25.1% / -6.63 ms**），`ShadowDepths` `1.730 → 0.509 ms`（**-70.6%**），显存仅 `+3.7 MB`。
- **VSM 缓存页失效验证（植被 WPO 剔除 0 vs 1800 cm）**：`ShadowDepths` `1.528 → 1.329 ms`（**-13.0%**）。
- **门禁汇总**：**`7 PASS / 1 WARN`**（`G6 Low SSIM 0.498 WARN` 为关闭 Lumen GI 与体积雾的预期物理边界，诚实保留告警不放宽阈值）。

> 参考集成：`Tools/DualGate/reference/Work3PerfGateSubsystem.{h,cpp}` 为原工程中的世界子系统参考源码（引用了宿主工程的 `WeatherSystemSubsystem` 与 `TacticalScanSubsystem` 接口），供按需移植适配。

![GPU Pass 堆栈拆解](Docs/assets/w3-gpu-breakdown.jpg)
![VSM 缓存页热图优化](Docs/assets/w3-vsm-cache.jpg)
![双门禁自动化仪表盘](Docs/assets/w3-dual-gate.jpg)

### CLI 使用示例

```bash
# 查看全部参数
python Tools/DualGate/run_dual_gate.py --help

# 使用自带实测目录结构分析
python Tools/DualGate/run_dual_gate.py --work-dir path/to/Work3 --log path/to/Work3DualGate.log

# 联动 UE 5.9 实机自动采集 + 分析
python Tools/DualGate/run_dual_gate.py --capture ^
  --ue-editor "C:/Program Files/Epic Games/UE_5.9/Engine/Binaries/Win64/UnrealEditor.exe" ^
  --project "path/to/YourProject.uproject" ^
  --map "/Game/Maps/YourShowcaseMap"
```

---

## 实测数据口径

完整数据表见 [`Docs/metrics_summary.md`](Docs/metrics_summary.md)。所有数字均为作者本地 RTX 4060 Laptop GPU 实测结果，可直接与 `Tools/DualGate/sample_data/` 下 JSON 交叉复验。

## License

[MIT License](LICENSE) © 2026 Huang Jian
