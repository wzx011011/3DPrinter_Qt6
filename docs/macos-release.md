# EmberSlice macOS arm64 分发与复验

[打包入口](../scripts/package_mac_bundle.sh)要求明确选择模式。旧命令 `bash scripts/package_mac_bundle.sh build` 会退出，单独设置 `APPLE_SIGNING_IDENTITY=-` 也不会启用临签。以本页命令为准。

| 模式 | 默认输出 | 用途 |
| --- | --- | --- |
| `--adhoc` | `build/EmberSlice-macos-arm64-adhoc.dmg` | 内部试用。App 临签，镜像无 Developer ID，不提交 Apple。Gatekeeper 可能拒绝。 |
| `--release` | `build/EmberSlice-macos-arm64.dmg` | 获授权的正式候选。会向 Apple 提交镜像，成功后只在本地生成产物。 |

[GitHub Actions](../.github/workflows/mac-release.yml) 保留原标签和手动触发，只产出带 `-adhoc` 的试用 artifact。没有 Release 写权限、证书导入或自动发布步骤。正式发布、替换线上文件和推送标签均需另行授权。

## 共同准备

从仓库根目录使用本仓库的 `build/`。按[构建规则](../.codex/rules/build-rules.md)准备已验证的 Apple Silicon Release 构建，启用 GUI 和 CLI，关闭 QML 热重载。核对源码、补丁、版本号和预期最低系统。保留原候选，提供同一卷上的新路径，目标文件或链接已存在会失败。脚本只对新暂存副本修复加载路径和签名。

需要 Xcode 命令行工具、Python 3、与构建匹配的 Qt 工具、Node.js 和 Three.js CAD 依赖。可预先运行 `bash scripts/cad/setup_threejs_sandbox.sh`，或将 `OWZX_THREEJS_NODE_MODULES` 指向已准备好的目录。缺依赖时打包可能联网准备 npm 模块及校验过的兼容库。镜像包含 Three.js 模块、TripoSR 安装脚本及依赖清单。Apple 芯片 Mac 上缺少 Node.js 或其他建模组件时，可在应用内确认下载并自动安装。

脚本先从已签名的应用生成临时镜像，再用 UDZO 最高压缩级别重新编码，减少 APFS 块之间的空隙。公证和安装验证都使用重压后的镜像。验收时核对最终 DMG 的 SHA-256，同一应用在不同镜像中的文件摘要与镜像摘要需分别记录。

## 临签试用

在未设置正式签名身份的环境中执行。自定义文件名必须以 `-adhoc.dmg` 结尾。

```sh
set -e
work="$(mktemp -d "$PWD/build/mac-trial.XXXXXX")"
dmg="$work/EmberSlice-macos-arm64-adhoc.dmg"
bash scripts/package_mac_bundle.sh --adhoc build "$dmg"
python3 -B scripts/verify_mac_bundle.py --mode adhoc "$dmg" --install-to "$work/recheck"
```

## 正式候选

仅在已获签名与上传授权的可信 Mac 上使用。发布负责人预先通过受控环境提供三个**非保密选择器**，不要把密钥、密码、证书内容、Apple ID 或配置文件正文写在命令、仓库、日志或 CI 变量中。关闭命令跟踪。打包脚本不会创建、导入或解锁钥匙串。

- `APPLE_TEAM_ID` 是批准的十位团队 ID，独立复验也要设置。
- `APPLE_SIGNING_IDENTITY` 是钥匙串中唯一有效的 Developer ID Application 完整名称或 40 位证书指纹。需有可用私钥及签名访问权。
- `APPLE_NOTARY_PROFILE` 是该团队已有的 notarytool 钥匙串配置名称。需由负责人事先核对所属团队。配置时遵循 [Apple 的公证流程](https://developer.apple.com/documentation/security/customizing-the-notarization-workflow)，使用交互方式或受管凭据。命令行只传非保密的配置名称。

先做独立预检。它会调用 `security find-identity`、定位 Xcode 工具并用 `notarytool history` 联网验证配置，不上传文件。预检通过无法保证私钥访问、时间戳服务或实际公证成功。

```sh
python3 -B scripts/verify_mac_bundle.py --mode release --preflight
```

以下命令会重新预检、签名并向 Apple 上传最终 DMG。只有获得明确授权后才执行。

```sh
set -e
work="$(mktemp -d "$PWD/build/mac-release.XXXXXX")"
dmg="$work/EmberSlice-macos-arm64.dmg"
bash scripts/package_mac_bundle.sh --release build "$dmg"
```

1. 完成 Qt 部署、加载路径修复、离线资源检查和 Three.js 几何冒烟。按 [Apple TN2206](https://developer.apple.com/library/archive/technotes/tn2206/) 从内向外签 CLI、动态库、原生 QML 插件、各实际 framework 版本、嵌套代码包和 App。正式代码启用 Hardened Runtime 和安全时间戳。`--deep` 仅用于验签。
2. 用 Apple 信任链、Developer ID Application 证书要求和团队 ID 核验签名，逐项查安全时间戳和运行时标志。按 [Apple 打包指南](https://developer.apple.com/documentation/xcode/packaging-mac-software-for-distribution) 创建只读压缩镜像并单独签名。
3. 交付单元为 DMG。只提交最外层镜像，等待 notarytool JSON 返回有效提交 ID 和 `Accepted`，再对 DMG 装订并验证票据。App 没有单独装订，不能据此宣称可将裸 App 另行分发。网络中断、拒绝或状态未知时停止，依提交 ID 在受控环境查询 Apple 历史和日志，核清状态再决定是否重新提交。禁止自动重试上传或降级临签。
4. 核验最终镜像、Gatekeeper 镜像策略和下述隔离安装流程。全部通过后才生成目标文件并输出 SHA-256。记录源码版本、构建设置、包版本、最低系统、提交 ID、最终摘要和验证退出码。工作目录中的临时安装会随打包退出清理。

## 对同一镜像独立复验

在同一源码版本的可信工作区，用前一步的 `dmg` 和新的验收目录。正式复验仅需要预期团队 ID，无需私钥或公证配置。核对摘要与打包输出相同。仅对来源可信的镜像运行，此命令会执行其中的 CLI。

```sh
set -e
shasum -a 256 "$dmg"
review="$(mktemp -d "$PWD/build/mac-review.XXXXXX")"
python3 -B scripts/verify_mac_bundle.py --mode release "$dmg" --install-to "$review/install"
```

[复验脚本](../scripts/verify_mac_bundle.py) 在正式模式先复查镜像签名、票据和 Gatekeeper。两种模式均验证镜像完整性、只读挂载、检查 Applications 链接、用 ditto 复制到全新目录并卸载。复查副本的代码签名、arm64 依赖、资源和示例，正式模式另检查 App 的 Gatekeeper 执行策略。通过后用隔离 HOME、临时目录和最小 PATH 执行随包 CLI，验证 STL → 3MF → 重开切片及 [G-code 契约](../scripts/verify_installed_gcode.py)，最后再次验签。日志和产物位于验收目录的 `logs/`、`jobs/`。

隔离目录没有提供操作系统沙箱。正式放行前还需在干净目标 Mac 上用保留下载隔离属性的同一 DMG 实测离线安装、首次启动、GUI 打开模型、切片、预览、保存重开和导出。覆盖最低支持版本，核对实际运行依赖，禁止移除隔离属性或关闭 Gatekeeper 来通过验收。详见 [Apple 公证要求](https://developer.apple.com/documentation/security/notarizing-macos-software-before-distribution)。

## 无签名轻量回归

```sh
bash -n scripts/package_mac_bundle.sh
shellcheck scripts/package_mac_bundle.sh
actionlint .github/workflows/mac-release.yml
python3 -B tests/perf/test_mac_bundle.py -v
```

测试替代 Apple 工具响应以覆盖拒绝路径。通过仅能说明本地流程控制符合测试预期，真实凭据、签名、网络公证、安装与运行须单列证据。

## 2.4.0 对应源码与随包声明

[候选说明](release-2.4.0-mac.md) · [源码恢复与构建](macos-source.md)

打包时在签名前生成 `Contents/Resources/Notices/`。按 arm64 Mach-O UUID 对照 Homebrew 安装文件。对已校验的兼容库记录替换来源和瓶装包 SHA-256。原始许可、Qt SPDX、字体声明和运行库清单随应用保留。另在 CAD 模块旁附两份 npm 许可。安装复验重新核对 UUID、许可清单和文件摘要。Homebrew 的许可字段是包级元数据，仍应以各组件的许可原文为准。

从与构建相同的本地提交生成对应源码。第二个参数为固定版本 Orca-deps-libnoise 1.0 的原始 ZIP，摘要与引擎依赖定义一致。输出目录需已存在且路径未占用。

```sh
bash scripts/package_mac_sources.sh "$work/EmberSlice-2.4.0-source.tar.gz" "$noise_zip"
```

对外提供二进制时，将与镜像一一对应的源码、校验清单和许可说明放在同一下载页。发布前需在最终签名镜像复核安装与启动。
