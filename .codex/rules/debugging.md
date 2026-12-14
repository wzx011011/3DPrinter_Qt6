# 故障定位

- 先核对构建版本、平台、启动参数和最短触发序列。入口为 `src/qml_gui/main_qml.cpp`。启动失败先检查应用可执行文件目录下的 `startup_diagnostics.log`。Windows 通常在 `build/`，macOS 本地包在 `build/OWzxSlicer.app/Contents/MacOS/`。区分新旧进程和写入时段，目录不可写时查进程输出。
- Windows 另查 `build/crash_dumps/` 的堆栈和转储。复查构建与加载的 Qt 版本、moc 生成物及头文件依赖。历史混合构建故障参阅 `git show 9ca540da:.codex/rules/build-rules.md` 的 Q13 记录。先保留现场，遵守构建目录保护规则。
- 确认 QML 警告的对象、线程和加载阶段。Qt 6 的 SpinBox.stepSize 为整数，浮点显示用缩放配合 textFromValue / valueFromText。TapHandler 和 HoverHandler 不拥有 Item.z。
- 遇到空白画面先分辨离屏、软件回退和实际 QRhi 后端，再关联活动对象、相机、资源提交和显示帧。禁止为诊断而挂起会话、改用户配置、传出未脱敏日志或关闭用户进程。
