# 移动与机甲更新检查

使用 Windows x64、VS 2022 x64 开发者命令提示符和 PowerShell 7。在仓库根目录按 BUILD.md 构建插件后运行以下命令。替换示例路径，Helpers 指向只含这一版三个托管组件的构建目录。每个渠道单独启动 pwsh，使用对应版本离线投影，禁止读取运行中的游戏程序集。

~~~cmd
tests\movement\Test-Native.cmd
pwsh -NoProfile -File tests/movement/Test-MovementUpdate.ps1 -Contracts "X:\snapshot\cn\contracts" -Helpers "X:\build"
~~~

原生检查生成 build-movement/ActionAnchorTests.txt 和 MovementReplay.txt。先查首个失败的枚举或签名。NativeActionState.hpp 负责原生模式和机甲阶段映射，MovementStates.cs 共享托管编号。检查投影、临时向量和可选信号时保留按能力降级的边界。公开构建仍使用 Build.ps1。

回放按 hover.6 的 33,750 帧输出逐字节比较。工具链或浮点输出变化时先比较首个不同帧。回放覆盖移动策略和飞行镜头，不经过 ShoulderPipeline.hpp 的进入条件。实机另查普通角色按 S 起步、机甲脱战后保持战斗形态在陆地后退和松键、水下后退、战斗及技能让权。CurMode 大于 1 对应 8192，不能单独判定仍在战斗。
