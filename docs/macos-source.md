# EmberSlice 2.4.0 · macOS Apple Silicon 源码构建

对应版本与引擎提交见源码包根目录的 `REVISION.txt`。此包适用于 macOS 27.0 arm64 上的本地复验。使用 Xcode 命令行工具、Homebrew、Python 3.11 或更新版本、Git 和 Node.js。应用与上游许可证见 `LICENSE`、`resources/licenses` 和引擎源码。磁盘镜像内的 `EmberSlice.app/Contents/Resources/Notices/components.json` 列出当次部署的运行库、来源、校验值和许可证元数据。Homebrew 滚动更新可能造成版本差别。

## 恢复源码

解开 tar.gz 并进入 EmberSlice 目录。仅源码压缩包需要以下命令。使用 Git 递归克隆时跳过此步。

```sh
bash scripts/restore_mac_sources.sh
```

脚本用随附的 `sources/engine.pack` 在空目录恢复原始 OrcaSlicer 提交并校验对象。首次运行 CMake 时会按顺序应用 `patches/orcaslicer/` 中的补丁。请保留恢复出的引擎 Git 元数据。源码包已把翻译定位信息和历史基准中的开发机目录改为相对路径。

## 编译与复验

在仓库根目录执行。首次安装 Homebrew 依赖及准备 JavaScript 依赖需要网络。libnoise 源码由 `sources/libnoise.zip` 提供，在 Git 检出中会按同一摘要下载。

```sh
set -e
brew install cmake ninja qt@6 boost gmp mpfr eigen nlohmann-json libomp opencv openvdb \
  cereal cgal nlopt assimp draco opencascade tbb libpaho-mqtt ffmpeg node
export PATH="$(brew --prefix qt@6)/bin:$PATH"
bash scripts/prepare_mac_libnoise.sh
bash scripts/cad/setup_threejs_sandbox.sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DOWZX_VERSION=2.4.0 -DOWZX_QML_HOT_RELOAD=OFF -DOWZX_ENABLE_WEBENGINE=ON \
  -DBUILD_LIBSLIC3R=ON -DLIBSLIC3R_FROM_SOURCE=ON -DBUILD_CLI=ON -DBUILD_TESTING=ON \
  -DDEPS_PREFIX="$(brew --prefix)" -DVCPKG_INSTALLED_DIR="$PWD/build/mac-libnoise" \
  -DCMAKE_PREFIX_PATH="$(brew --prefix qt@6);$(brew --prefix);$PWD/build/mac-libnoise"
cmake --build build --parallel 5
QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure --parallel 4 -E '^VisualRegressionTests$'
python3 -B tests/perf/test_mac_bundle.py
bash scripts/package_mac_bundle.sh --adhoc build
```

`VisualRegressionTests` 使用 Windows 金样。查看 Mac 的 [打包说明](docs/macos-release.md) 和 [测试记录](tests/README.md)。磁盘镜像为本地临签试用包。
