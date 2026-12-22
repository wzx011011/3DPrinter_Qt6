# Vibe 3D 本地单图重建

选择透明背景 PNG 或白底 PNG、JPEG。一个主体应完整入镜，最好保留四周留白。原图最多 64 MiB、2400 万像素，动画图无效。白底通过从边缘连通的近白像素识别，白色物体、阴影或复杂背景建议先手工抠图并保留透明通道。

在 AI 输入框要求“从图片重建选中的配件”，或在 Vibe 3D 替换模式点击「从图片重建 3D」。Apple 芯片 Mac 缺少环境时会提示下载，确认后自动安装独立的 Python 3.12 环境、依赖和权重，并继续当前预览。请为下载和安装临时文件预留约 6 GB 空间，完成后约占 2.3 GB。取消后可再次选择图片继续下载权重。

应用先检查已有环境。自动安装目录为应用数据目录的 `local-ai/triposr`，其中 `venv` 提供解释器，`runtime` 存放推理资源。显式环境变量仍优先。下载器校验源码归档、配置和权重，uv 仅安装 [锁定散列的二进制包](../scripts/cad/triposr-requirements.txt)，完成自检后启用。

此路径在本机运行 TripoSR，独立于聊天模型。推理阶段不下载模型，不上传图片。推理禁用 Hugging Face 联网与遥测。请仅安装来自受信来源的 Python 和依赖包，脚本的离线设置不能替代对第三方可执行代码的审核。

## 手动准备离线运行环境

已在 macOS、Apple Silicon、Python 3.12 验证。安装目录需要约 2.3 GB 可用空间。默认解释器为 `~/.cache/owzx-cad-venv/bin/python`，推理使用隔离模式，不读取系统和虚拟环境的 site-packages。预先准备下列离线包，目录名按表中相对路径放置。

| 路径 | 内容 |
|---|---|
| `tripo/source.tar.gz` | VAST-AI-Research/TripoSR 源码快照，顶层目录 `TripoSR-main`，SHA-256 为 `2e601bcf7c8e0dd74c8f1d4f84a1d250a83f5a7f735ee8cfc947e8b6d48d5469` |
| `tripo/config.yaml`、`tripo/model.ckpt` | stabilityai/TripoSR 模型配置和权重，权重 SHA-256 为 `429e2c6b22a0923967459de24d67f05962b235f79cde6b032aa7ed2ffcd970ee` |
| `tripo/dino.json` | facebook/dino-vitb16 的 config.json |
| `ai/` | 已解包的同平台 Python 3.12 依赖及其元数据、动态库和传递依赖。实测 torch 2.8.0、transformers 4.48.3、huggingface-hub 0.36.2、einops 0.8.2、omegaconf 2.4.0、Pillow 13.0.0、imageio 2.38.2、numpy 2.5.5、scipy 1.18.1、scikit-image 0.26.0、trimesh 5.2.5 |

在仓库根目录使用受信的本地包安装。若 trimesh 单独存放，追加 `--trimesh-dir /绝对路径/依赖目录`，目录内应直接包含 `trimesh/` 和 `trimesh-5.2.5.dist-info/`。

```sh
~/.cache/owzx-cad-venv/bin/python -ESB scripts/cad/setup_vibe_reconstruction.py /绝对路径/离线包
```

安装脚本保留上游 LICENSE，校验源码归档、适配后的源码、配置文件和模型权重，仅复制需要的模型资源。它将 DINO 配置指向本地文件，限制 PyTorch 只加载权重，使用已有选区和 scikit-image 提取曲面，因而无须 rembg 和 torchmcubes。手动提供的 Python 依赖目录由安装者审核，离线脚本未逐包校验。默认安装到 `~/.cache/owzx-triposr`，拒绝覆盖已有目录。使用 `--destination` 指向其他空闲路径时，启动应用前将 `OWZX_TRIPOSR_HOME` 设为该目录的绝对路径。可用 `OWZX_TRIPOSR_PYTHON` 显式指定受信 Python 3.12 可执行文件的绝对路径。不要把这两项设为导入工程提供的路径。

## 运行与检查

应用在后台启动独立进程，取消或超过 5 分钟会停止推理并清理临时文件。推理优先使用 MPS，也可运行于 CPU。每次推理重新核对模型和源码摘要。macOS 应用从包内 `Contents/Resources/scripts/cad/vibe_reconstruct.py` 加载脚本。开发时可以单独验证已安装的模型，输出路径须尚不存在。

```sh
~/.cache/owzx-cad-venv/bin/python -ISB "$PWD/scripts/cad/vibe_reconstruct.py" \
  "$HOME/.cache/owzx-triposr" /绝对路径/主体.png /绝对路径/候选.stl 64
```

示例将最长边缩放为 64 mm，正面朝向 −Y，Z 轴向上，底面落在 Z=0。推理使用 192³ 密度场，仅保留绝对体积最大的连通壳，过滤漂浮碎片时也可能丢失独立零件。导出后重新读取 STL 验证封闭性、绕向、正体积和尺寸。单张图看不到的部分由模型推断，孔位、接触处、薄壁和悬垂仍需在采纳前查看多视图，并在切片预览中复核。
