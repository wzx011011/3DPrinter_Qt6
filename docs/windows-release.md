# Windows 发布与验收

[Windows 工作流](../.github/workflows/tag-build.yml)使用 Windows Server 2022、MSVC 2022 x64、Qt 6.12、CMake 3.31、Ninja、Python 3.12 和 Inno Setup 6。以同次运行的提交、子模块、补丁、生成版本、测试报告和安装包 SHA-256 关联证据。未提交的本地文件不会进入 GitHub Actions。

## 在已有的 Windows 工作区复验

Qt 6.12 MSVC x64 套件需包含 Qt Serial Port，供 Qt Positioning 的 NMEA 插件使用。打包时从构建目录复制原生依赖，Qt 库统一由本次套件的 `windeployqt` 部署。`Assert-WindowsQtRuntime` 核对版本、套件来源和插件依赖，避免复用旧构建目录中遗留的 Qt 库。

从仓库根目录执行。先确认 `cmake --version` 使用 3.31 系列，`DEPS_PREFIX` 指向本机的 OrcaSlicer 依赖安装目录。如果旧前缀中的 CGAL 缺少 `CGAL/Named_function_parameters.h`，可将[上游固定的 CGAL 6.2.1](../third_party/OrcaSlicer/deps/CGAL/CGAL.cmake) 独立安装在项目的 `.deps` 目录，用 `CGAL_DIR` 指向包含 `CGALConfig.cmake` 的目录。这样可以保留共用前缀，避免影响其他项目。

以下示例适用于 16 GiB 内存、已准备好独立 CGAL 和 Qt 套件的机器。两个并发参数分别限制 Ninja 总并发数和引擎编译并发数。MSVC 报 C1060 时先查看系统可提交内存，必要时将两项均降至 1，在同一 `build/` 目录续编。

```powershell
$env:CGAL_DIR = (Resolve-Path .\.deps\CGAL-6.2.1\lib\cmake\CGAL).Path
$env:CMAKE_BUILD_PARALLEL_LEVEL = '2'
$env:OWZX_ENGINE_COMPILE_JOBS = '2'
$env:OWZX_RENDER_BENCH = '1'
$env:OWZX_RENDER_BENCH_BACKEND = 'd3d11'
$env:OWZX_SLICE_GATE = 'force'
powershell.exe -NoProfile -ExecutionPolicy Bypass -File scripts\auto_verify_with_vcvars.ps1
```

本机验证指定版本的安装包时，在构建前设置 `OWZX_RELEASE_VERSION` 为与候选包相同的版本号。脚本将嵌入 QML 并重新配置同一个构建目录。Windows 启动探针为每次验证创建独立的临时配置目录，核对 INI 路径、Qt 数据目录和首帧日志。启动日志会显示该次目录。日常启动不设置 `OWZX_ISOLATED_HOME`。

## 选择入口

| 事件 | 用途 | 可产生的结果 |
| --- | --- | --- |
| 向精确分支 `candidate/windows-verify-20261221` 推送 | 独立验证，无需标签 | 只读构建任务，Actions 只上传测试、性能和诊断日志。ZIP 和安装器只在运行器内用于验收。该分支不上传切片文件或截图 |
| `workflow_dispatch` 选择分支 | 手动验证选中分支的提交 | 同样不上传发行包、不建标签或 Release。其他分支允许保留测试 G-code 和失败截图，显式选择 `capture_visual_candidates` 可另外采集待审图，不改变原判定 |
| 推送版本标签 | 已批准的正式发布 | 接受 CMake 版本格式 `vX.Y[.Z[.N]][-suffix][+metadata]`，保留历史两段标签，后缀和元数据仅限字母数字。跨平台版本建议使用三段数字。所有检查通过后才上传 ZIP 与安装器，由单独的写权限任务发布到对应 GitHub Release |

手动入口需要工作流已在默认分支注册、所选分支包含对应工作流以及操作者具有运行权限。手动指定标签、其他事件、无效标签和非预期提交均不能进入正式发布。验证时不要创建或推送标签。其他分支的普通推送不触发这个工作流。

构建任务使用 `contents: read`，检出不保留凭据。发行包上传和发布任务分别校验推送事件、标签引用、发布资格和成功结果。只有发布任务有 `contents: write`。验证分支使用源码默认版本，以提交 SHA 标识日志。正式标签去掉前导 `v` 后传入 `OWZX_VERSION`。打包核对生成的 `buildinfo.h`、安装器产品版本和已安装 CLI 的 `--version`。分支构建不能替代重新注入正式版本后的同包验收。

## 复核顺序

1. 先核对依赖来源、上游 gitlink 和补丁。运行以下轻量回归，第二条用 Python 3.12。它们只检查脚本、事件、版本和包校验器。
   ```powershell
   powershell -NoProfile -ExecutionPolicy Bypass -File tests/perf/test_windows_gate.ps1
   python -B tests/perf/test_windows_package.py
   ```
2. 在 Windows 独立环境按[构建规则](../.codex/rules/build-rules.md)运行规范脚本。CI 强制切片门禁，再运行同机阶段基准。脚本保留全部原有 18 套必需 QtTest，并从当前配置的 CTest 清单补充原生 Qt 测试。脚本型 CTest 和仅在其他平台注册的测试不计入 Windows QtTest 数。对照构建目标、逐套 `build/*.verify.txt`、原生日志和 E2E 前置探测。缺失、失败、跳过、黑名单或不完整报告均阻塞。按影响另验 RenderBench。
   ```powershell
   powershell -ExecutionPolicy Bypass -File scripts/auto_verify_with_vcvars.ps1
   powershell -NoProfile -ExecutionPolicy Bypass -File scripts/perf/run_stage_bench.ps1
   ```
3. 查 `build/perf_out/slice_gate_report.json` 的版本、模式、各层结果，以及阶段基准所有轮次。较早 UI 失败后独立采集的切片证据、分支安装检查即便成功，也保留整次作业的失败。旧截图和切片金样的差异见 [Windows 历史记录](../tests/README.md#k1c-默认配置下的-windows-验收)。禁止自动替换或放宽基线。按相同硬件和输入复测性能，需更新基线时另行人工复核。
4. 对照[包检查器](../scripts/verify_windows_package.py)。发布目录含双端程序、六语翻译、Qt/QML 和 WebEngine、MSVC 运行库、完整 OCCT、厂商配置、纹理、模型、引擎信息、混色资源和重建脚本。检查脚本与源文件一致，再逐文件核对 ZIP 和全新安装目录。验收使用清理开发工具搜索路径的环境，执行 Block20XY 导入、排列、保存 3MF、重开切片、K1C G-code 契约检查、GUI 首帧、正常关闭和卸载保留用户文件。
5. 在目标 Windows 10/11 x64 机器上另行验收同版安装包、签名和分发策略、真实 D3D11、首启、GUI 导入、切片、预览、导出与重开。使用无开发工具的干净账户，记录机器、驱动、文件哈希、实际交互和异常。工作流的启动探测不能证明真实 GPU 和完整 GUI 流程。当前流程未配置 Authenticode 签名。既有正式标签路径会自动发布，所有需要发布前完成的人工审核必须先由发布负责人协调，不能用正式标签试跑。

## 功能边界

Windows 重建脚本固定在程序旁的 `resources/scripts/cad/vibe_reconstruct.py`，不回退构建机或当前目录。可选的[本地重建](vibe-reconstruction.md)还需受信的 Windows Python 3.12、对应平台依赖和模型，默认解释器为 `~/.cache/owzx-cad-venv/Scripts/python.exe`，可通过 `OWZX_TRIPOSR_PYTHON` 和 `OWZX_TRIPOSR_HOME` 指定绝对路径。包中不含这些大型依赖。脚本部署检查不代表 Windows 推理已通过。

参数化 CAD 还依赖操作系统级隔离。当前 [CadSandboxRunner](../src/core/services/CadSandboxRunner.cpp) 仅实现 macOS 隔离，Windows 拒绝执行不受信脚本。单独安装 Python 或 Node.js 无法补齐此能力。涉及这一路径的测试失败或跳过仍属发布阻塞。
