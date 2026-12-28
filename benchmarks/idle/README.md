# YUANkeyboard 空闲资源对比

在本机 macOS 15.8.2、arm64、16 GiB 内存、Apple Swift 6.2.3 上测试。目标是估计保留菜单栏入口的常驻成本，辅助架构选型。测试程序只含应用入口、模拟事件源和最简菜单，未接入键盘、Agent、日志或设置窗口。没有安装或测试 Rust。

| 程序 | 入口和界面 | 内存占用中位数 MiB | 空闲 CPU 中位数，单核 % |
| --- | --- | ---: | ---: |
| bg-c | C，无界面 | 0.84 | 0.00043 |
| bg-swift | Swift，无界面 | 1.02 | 0.00037 |
| menu-objc | Objective-C 与 AppKit | 8.84 | 0.00835 |
| menu-swift | Swift 与 AppKit | 8.69 | 0.00723 |
| menu-swiftui | SwiftUI MenuBarExtra | 12.94 | 0.00910 |

两个 AppKit 版本三轮范围有重叠，不足以判断哪种语言更省内存。SwiftUI 菜单版本三轮都比 Swift AppKit 版本高。无界面与菜单栏提供的功能不同。无界面结果只用于估计取消常驻界面后的开销量级。各程序共用 C 监听器，未比较不同语言实现完整业务逻辑的成本。

## 方法

- 每轮同时运行五个优化编译的独立进程，轮换菜单进程的启动顺序。程序通过 Dispatch 监听父进程的私有管道。启动确认后等待 2 秒，每轮约 12 秒，共 3 轮。菜单不展开，不运行界面动画。测试脚本 Python 进程不计入被测进程。
- 使用 [Apple 介绍的物理内存占用指标](https://developer.apple.com/videos/play/wwdc2022/10106/)，从 proc_pid_rusage 的 ri_phys_footprint 读取，每秒一次，每轮取 12 次的中位数，最后取三轮中位数。只计进程自身，未计入 WindowServer 等其他进程的资源。此指标和 ps 的 RSS 含义不同。
- CPU 取 getrusage 的用户态与系统态累计时间差，除以实际墙钟时间，再乘以 100。包含采样请求的少量唤醒开销。短时空闲读数只适合判断量级，无法推出处理事件、打开设置或长时待机的表现。
- [每轮数据](results.csv)保留实际计时。验证正式版本时还应测量接入 Agent 后长期空闲、多个会话同时更新、打开及关闭设置后的内存变化。

## 复测

在本目录执行下列命令。菜单栏会暂时出现三个 YK 图标，测试结束自动退出。仅使用本地编译工具和 Python 3 标准库。

```sh
d=$(mktemp -d)
sh build.sh "$d" && python3 measure.py "$d"
```
