# 故障定位

- 先核对构建版本、平台、启动参数和最短触发序列。入口为 `src/qml_gui/main_qml.cpp`。启动失败先检查 Qt `AppLocalDataLocation/log/startup_diagnostics.log`。隔离测试可将 `OWZX_DIAGNOSTIC_DIR` 指向单独的绝对目录。区分新旧进程和写入时段，目录不可写时查进程输出。
- Windows 另查 `build/crash_dumps/` 的堆栈和转储。复查构建与加载的 Qt 版本、moc 生成物及头文件依赖。历史混合构建故障参阅 `git show 9ca540da:.codex/rules/build-rules.md` 的 Q13 记录。先保留现场，遵守构建目录保护规则。
- 确认 QML 警告的对象、线程和加载阶段。Qt 6 的 SpinBox.stepSize 为整数，浮点显示用缩放配合 textFromValue / valueFromText。TapHandler 和 HoverHandler 不拥有 Item.z。
- 遇到空白画面先分辨离屏、软件回退和实际 QRhi 后端，再关联活动对象、相机、资源提交和显示帧。禁止为诊断而挂起会话、改用户配置、传出未脱敏日志或关闭用户进程。

## 控制排查成本

先按[证据约定](../../.agents/skills/evidence.md#按需读取和交接)取摘要。将编译、测试或打包输出重定向到本轮独立日志，紧接命令保存退出码。以下示例在仓库根目录的独立 shell 中执行，先确认目标已构建。最后返回测试原始状态。

```sh
run=$(mktemp -d "$PWD/build/verify-XXXXXX") || exit 1
printf '%s\n' "$run"
rc=0
QT_QPA_PLATFORM=offscreen ./build/E2EWorkflowTests retractionTowerSlicesWithIsolatedOverrides >"$run/test.log" 2>&1 || rc=$?
grep -E '^(PASS |FAIL!|SKIP |QFATAL|Totals:)' "$run/test.log" | tail -20
if [ "$rc" -ne 0 ]; then grep -m 1 -A 6 -E 'FAIL!|QFATAL' "$run/test.log" || tail -20 "$run/test.log"; fi
exit "$rc"
```

摘要只用于定位。核实目标用例确实执行，检查所有跳过项和异常退出。先单跑复现，再根据共享状态、顺序依赖或并发影响扩大到相关套件。修复后按[分级验证](build-rules.md#verification-by-change)收口。
