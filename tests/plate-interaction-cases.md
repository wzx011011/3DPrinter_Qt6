# 准备页多盘交互回归清单

删除平板后，模型保留在盘外。用户可以点选、拖回或从右键菜单选择目标盘。清空平板会移除盘上内容。两个操作都可撤销。

## 组合范围

- 盘数从 1 到 36。每一种盘数下，逐一选择每个当前盘，再逐一尝试删除每个盘。共 16,206 种组合，包含最后一盘拒绝删除。每组还检查负数和超出范围的索引。
- 窗口使用 2、3、5 盘，逐一删除每个盘，分别以该盘和它的下一盘为当前盘，末尾回到第一盘。共 20 行。窗口测试使用两个实体方块，按场景包围盒投影鼠标坐标，检查实际选中对象。2 盘中删除当前盘的分支用鼠标点击删除图标，通过对话框方法取消和确认。其他分支通过编辑器删除。
- 回盘使用 2、3、4、5、10、36 盘，取首、中、尾去重后的 17 个位置。每个位置分别走菜单对应的编辑器操作、按源索引批量移动和拖动接口，共 51 行。使用 190 × 160 mm 矩形盘，检查跨行时的坐标方向、网格列数变化和目标盘局部位置。窗口另有两行发送鼠标按下、移动、释放事件，拖回唯一剩余盘。

## 操作和断言

| 场景 | 操作与预期 | 自动用例 |
|---|---|---|
| 最后一盘、无效盘号 | 拒绝删除，原盘和模型均保留 | P · plateRemovalTopology |
| 删首盘、中间盘、末盘 | 删除当前盘时选前一盘，删第一盘仍选第一盘。删其他盘时当前盘身份不变 | P · plateRemovalTopology |
| 取消删除、再次确认 | 取消后原盘及对象归属不变，确认后只少一个盘 | Q · plateRemovalMouseRecovery |
| 盘外停放与压线 | 完全停放时无越界红屏，中心在停放区但模型仍压住热床时继续警告 | P · parkedObjectOverlappingBedStillWarns，Q · plateRemovalMouseRecovery |
| 盘外单击、切回其他对象 | 模型和视口选中同一对象，不把盘外模型归入当前盘 | Q · plateRemovalMouseRecovery |
| 撤销、再点选、重做 | 模型回到原盘后能选中，重做后在盘外仍能选中 | Q · plateRemovalMouseRecovery |
| Ctrl 加选和取消 | 盘上和盘外可混选，再次切换仅取消对应对象 | Q · plateRemovalMouseRecovery |
| Shift 框选、Shift + Alt 反选 | 框取盘外对象，再用同一区域取消 | Q · plateRemovalMouseRecovery |
| 右键与单盘返回 | 右键命中盘外对象，菜单上下文无盘号，仍能使用移动到盘 | Q · plateRemovalMouseRecovery |
| 鼠标拖回、撤销 | 拖至唯一剩余盘，盘上原对象不动，撤销后恢复盘外位置 | Q · plateRemovalMouseRecovery |
| 盘外空盘、回盘、两退两进 | 空盘无可切对象，回盘后能发起切片。两次撤销再重做后，位置、身份、归属和重建结果一致 | P · parkedObjectReturn |
| 锁盘、禁打、坏索引、重复移动 | 非法批次不改位置或历史，重复索引只移动一次，重复目标不多建撤销步 | P · parkedObjectReturn |
| 连删、删对象、清空、加盘、批量回盘 | 保留盘外对象，撤销恢复原对象身份。新编辑截断旧的重做历史，连续撤销恢复原盘序 | P · consecutiveRemovalRecovery |
| 相同来源的不同实例 | 盘外实例可点，其他盘实例不会抢走当前命中，装配和预览沿用各自筛选。仅变归属时复用网格 | O · preparePicksParkedInstancesWithoutOpeningOtherBeds |
| 同一模型分盘、锁住另一个副本 | 选中的实例可独立回盘，锁盘上的实例不动。检查 3MF 重开、逐层指令、实际切片外墙坐标和撤销后结果失效 | P · plateLayerInstructionsFollowIdentityThroughReslice |
| 复制盘、重排、撤销 | 跨网格换列后仍按实例保持相对位置和盘身份 | P · reflowAndClonePreserveEveryInstance |
| 只排一盘、锁盘、排满后加盘 | 保留其他盘，尊重锁定，容量不足时扩盘 | P · arrangeScopedToOnePlateLeavesOtherPlatesAlone、lockedPlateExclusion、arrangeOverflowCreatesNewPlates |
| 复制模型、自动排列 | 排列后的每个模型仍可点击，选择与视口同步 | Q · multiModelLeftClickSelectionAndCheckboxAlignment |
| 切片中编辑、预览切盘 | 过期结果不能覆盖新状态，预览切盘显示目标盘结果 | P · sliceInvalidationRejectsInFlightResult、Q · previewPlateSwitchRendersActiveResult |

## 复跑

在仓库根目录使用已按项目约定配置的 build 目录。P、Q、O 分别对应以下三个测试程序。定向命令覆盖新增场景及相关既有用例。完整集成按当前平台的构建规则运行。

```sh
cmake --build build --target PartPlateTests QmlInteractiveUiTests ObjectPickingTests --parallel
export QT_QPA_PLATFORM=offscreen
./build/PartPlateTests plateRemovalTopology parkedObjectReturn parkedObjectOverlappingBedStillWarns consecutiveRemovalRecovery \
  plateLayerInstructionsFollowIdentityThroughReslice reflowAndClonePreserveEveryInstance \
  arrangeScopedToOnePlateLeavesOtherPlatesAlone lockedPlateExclusion \
  arrangeOverflowCreatesNewPlates sliceInvalidationRejectsInFlightResult
./build/QmlInteractiveUiTests plateRemovalMouseRecovery \
  multiModelLeftClickSelectionAndCheckboxAlignment previewPlateSwitchRendersActiveResult
./build/ObjectPickingTests preparePicksParkedInstancesWithoutOpeningOtherBeds
```

盘数、当前盘和删除盘号的组合做了穷举。其余操作按常用路径和边界选样。Qt 离屏事件、原生 Metal 窗口、实际 G-code 和实物打印各自独立验收。
