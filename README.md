# YUANkeyboard

把 EM60 键盘底部的一圈灯变成 Codex Desktop 的状态指示灯。浅蓝呼吸表示任务执行中，琥珀色提醒你回来确认，绿色和红色分别表示完成和异常。支持多会话，不用刷固件。

[下载 v0.1.2 · Apple Silicon](https://github.com/Hy0IU/YUANkeyboard/releases/download/v0.1.2/YUANkeyboard-0.1.2-macOS-arm64.zip) · [版本说明与校验文件](https://github.com/Hy0IU/YUANkeyboard/releases/tag/v0.1.2) · [从源码构建](#构建测试与性能)

![YUANkeyboard 概览，显示 EM60 连接状态、执行中灯效和登录项开关](docs/overview.png)

## 安装

- **系统**　Apple Silicon Mac，macOS 15 或更高版本。实测系统为 macOS 15.8.2。
- **键盘**　有线 EM60，USB 设备名 Solodros EC BM60，VID/PID 为 `5594:0005`，VIA 协议版本 12。其他 PCB 或固件暂未验证。
- **事件源**　Codex Desktop。请先在桌面应用中运行一次任务，让客户端创建本地会话目录。暂未适配 Codex CLI 或其他 Agent。

下载 ZIP，解压后将 `YUANkeyboard.app` 放入「应用程序」文件夹。此版本使用本地临时签名，未经 Apple 公证，macOS 可能阻止直接打开。也可以从源码构建。

## 使用

1. 打开 YUANkeyboard，在「概览」点击「启用后台」，确认 EM60 已连接且 Codex 事件源正在监听。
2. 在「灯效」选择状态，点击「实机预览」。拖动滑块、输入数字或换颜色时，键盘会同步更新。满意后点击「保存设置」。
3. 关闭设置窗口后，后台继续运行。在「会话」中可以清除单条提醒或批量清除完成和异常提醒，不影响 Codex 任务。
4. 若要使用 VIA 手动改灯，请先暂停联动。卸载前请关闭「登录时自动启动」并停止后台，再将应用移到废纸篓。

![完成提醒的亮度、呼吸速度、常亮时长和低亮度设置](docs/lights.png)

亮度和速度可输入 0 至 100 的整数，常亮时长可输入 1 至 60 秒。速度百分比对应固件参数，实际周期随键盘而定。执行和等待预览在最后一次调整后持续 10 秒。完成和异常预览先常亮，再呼吸 6 秒。停止预览会恢复当前任务灯效，未保存的修改仍保留在窗口中。

### 登录时自动启动

开关默认关闭。打开后，应用通过 macOS 的 [SMAppService](https://developer.apple.com/documentation/servicemanagement/smappservice) 注册当前用户的启动项。若提示需要批准，点击「打开系统设置」，在「登录项与扩展」中允许后台活动。

登录时仅启动灯效后台，设置窗口不会打开。启用时系统也可能立即启动后台。手动「停止后台」不会关闭登录项，下一次登录仍会启动。关闭开关后，系统可能同时结束由登录项启动的后台。若想继续本次联动，点击「启用后台」即可。

## 数据与隐私

后台通过文件系统通知读取 `$CODEX_HOME/sessions`（默认 `~/.codex/sessions`）中本机桌面主会话新增的 rollout 记录。启动时建立文件位置索引，不重放旧消息。对最近的 64 个日志额外监听写入，避免文件长时间打开时错过任务。其余文件仍通过目录事件跟踪，通知可能延迟。若在执行中启用后台，收到同一主会话的新活动记录后可接上执行状态。读取记录时会经过含有对话内容的数据，只提取判断事件所需的字段，不保存正文，不联网，不修改 Codex 设置或 hooks。会话及提醒保存在内存中，重启后不保留。设置进程只在打开时刷新状态。

本地目录 `~/Library/Application Support/YUANkeyboard` 存放套接字、锁文件、保存后的参数和接管期间的恢复快照。恢复快照仅用于相同系统启动会话中的同一 USB 设备实例。后台只临时调整 VIA RGB Matrix，未使用 SAVE。意外退出后重新启动会尝试恢复同一设备。

## 默认灯光

| 状态 | 初始设置 |
| --- | --- |
| 空闲 | 恢复接管前的灯效。本机初始亮度为 0 |
| 执行中 | 浅蓝呼吸，亮度 60%，速度 125/255 |
| 等待交互 | 琥珀色呼吸，亮度 80% |
| 执行完成 | 绿色常亮 3 秒，未读时转为 20% 亮度呼吸 |
| 执行异常 | 红色常亮 10 秒，未读时转为约 24% 亮度呼吸 |

常亮时长可分别设置为 1 至 60 秒。手动中断清除该会话的状态。使用 96 个并发会话槽，满载后优先回收最早的终态记录。

### 多会话与两阶段提醒

显示优先级从高到低为 **等待交互 > 执行异常 > 刚刚完成（常亮期） > 执行中 > 已完成但未读（呼吸期） > 空闲**。完成的两个阶段共享同一个会话状态。异常在两个阶段都保持高优先级。

常亮到期或查看对应会话时重新判断优先级。比如 A 正在运行，B 刚完成，先显示绿色常亮，随后恢复 A 的执行呼吸。B 的未读提醒保留，等 A 不再占用灯光时仍可显示。查看 B 后清除 B 的提醒，查看其他会话不影响 B。若常亮期间已经查看，直接清除提醒。

## 后台与设置应用

日常只运行一个无界面后台进程，菜单栏和 Dock 均不留常驻图标。需要配置或检查状态时打开 YUANkeyboard.app。后台可以手动启停，也可以随用户登录启动。

- **C + IOKit 后台**负责接收 Agent 事件、汇总多个会话、管理提醒时长和控制 EM60。采用事件通知和一次性定时器，呼吸动画交给键盘固件。
- **Swift + AppKit 设置应用**按需启动，显示键盘连接和会话状态，提供手动清除提醒的入口。可按状态调整颜色、亮度、呼吸速度，分别设置完成和异常的常亮时长。配置保存在 Mac 本地。
- **本地通信**由设置应用向后台请求预览和更新配置。仅后台操作键盘，避免两个进程同时收发 VIA 指令。

### 操作行为

| 操作 | 行为 |
| --- | --- |
| 关闭设置窗口 | 设置进程退出，后台继续联动。若正在预览，结束预览并按最新会话状态显示 |
| 暂停联动 | 恢复接管前的灯光，后台保留会话状态。恢复联动时重新判断当前状态 |
| 停止后台 | 恢复接管前的灯光并退出后台，下次手动启用或通过登录项启动后恢复联动 |

## 联动范围与已知限制

- 识别桌面主会话新增的开始、完成、明确终止错误和中断。不会根据工具报错、普通问句或长时间无响应猜测失败或等待。仅当出现明确阻塞问询或计划模式的结构化等待事件时亮等待灯。未写入本地记录的权限审批、异常可能无法自动显示。
- 常亮期结束时检查对应会话的已读回执。通过只读方式查询本机 `state_5.sqlite` 中的 `thread_read_receipts`，仅当最近发布的回复编号与记录的本轮编号匹配且没有未读标记时自动清除。如客户端未提供回执、格式改变或未同步，可在「会话」手动清除。应用启动前已经开始的任务可能要到下一次事件才显示。
- 本地记录格式属于 Codex 的内部实现，版本变化可能影响识别。若出现事件源未就绪，请确认 Codex Desktop 已创建会话，再停止并重新启用后台。
- 保留键盘自身的 10 分钟熄灯设置。长时间不操作、睡眠唤醒及物理拔插后的行为还需长期验证。若键盘总开关关闭，请先在 VIA 开启。

## 构建、测试与性能

安装 Xcode Command Line Tools 后，在终端中运行以下命令。

```sh
git clone https://github.com/Hy0IU/YUANkeyboard.git
cd YUANkeyboard
make app
open build/YUANkeyboard.app
```

运行 `make check` 用隔离目录和模拟设备进行测试，另需 Python 3。测试不要求修改 Codex 配置。

实机复测前请先停止其他 YUANkeyboard 后台并退出 VIA。运行 `make build/read`，然后运行 `PYTHONDONTWRITEBYTECODE=1 python3 tests/integration.py build/yk-core --usb`。测试会短暂切换键盘灯光并比对恢复前后的读数。只读采样已启动的后台可用 `python3 tests/running.py "$HOME/Applications/YUANkeyboard.app/Contents/MacOS/yk-core"`。

[初版验收记录](reports/verification.md) · [架构选型时的最小原型对比](benchmarks/idle/README.md)

## 实机核对

- macOS 识别为 Solodros EC BM60，USB VID/PID 为 `5594:0005`。Raw HID 接口的 Usage Page / Usage 为 `FF60:61`，收发各 32 字节，符合 [QMK Raw HID 文档](https://docs.qmk.fm/features/rawhid)。查询程序只打开这个接口，不监听按键。
- 实测键盘配套的 `EM60固件.json` 与 `EM60_VIA_V3_FULL_ASCII_FIXED.json` 都是 VIA 界面定义。灯光配置完全相同，差异在连发键间隔的字段名。`ec_bm60.layout.json` 的设备 ID 为 `0x55940005`，包含 6 层键位和宏，不能用它恢复整机固件或当前灯光。
- 两次独立查询结果相同。表中请求为十六进制前缀，其余字节补零。除版本号外，返回值用十进制表示。

| 查询 | 请求 | 读数 |
| --- | --- | --- |
| VIA 协议版本 | `01` | `0x000C` |
| RGB 亮度 | `08 03 01` | 0 / 255 |
| RGB 灯效 | `08 03 02` | 4，按本地菜单为左右渐变 |
| 灯效速度 | `08 03 03` | 42 |
| 色相、饱和度 | `08 03 04` | 180、163 |
| 灯光总开关 | `08 05 01 00` | 1，开启 |
| 自动关闭时间 | `08 08 21` | 10 分钟 |
| 指示灯常亮 | `08 06 01` | 0 |
| Caps Lock、Layer 0 指示灯效果 | `08 06 03 01`、`08 06 03 03` | 均为 0 |

### 复查

在本目录运行以下命令。程序只发送协议版本和灯光读取请求，编译使用 macOS Command Line Tools。

```sh
build_dir=$(mktemp -d)
clang -Wall -Wextra em60-read.c -framework IOKit -framework CoreFoundation -o "$build_dir/em60-read" && "$build_dir/em60-read"
```

## 能控制到什么程度

[迈从项目](https://github.com/deming0901-commits/maicong-huazuqi)从 DeepSeek Harness 接收状态，聚合多个会话后用 [QHW 协议](https://github.com/deming0901-commits/maicong-huazuqi/blob/HEAD/Sources/HarnessLightCore/MchoseProtocol.swift)控制 G87 V3 侧灯条。EM60 可借用状态映射思路，灯光部分改用 VIA。若使用其他 Agent，也要替换事件来源。

本地定义第 316–366 行列出通道 3 的亮度、效果、速度、颜色，与 [VIA 菜单规范](https://www.caniusevia.com/docs/custom_ui/)和 [QMK VIA 实现](https://github.com/qmk/qmk_firmware/blob/master/quantum/via.c#L665-L747)一致。菜单含 30 个选项，包括关闭、单色和呼吸。实机已确认四周底灯可见。通道 6 的锁定键和层指示灯菜单只提供“全部灯珠”，没有看到按键或灯珠寻址接口。5 × 15 是按键矩阵，不能据此推断 LED 数量。

## 已对比的整圈流动灯效

目标是让 Agent 状态驱动 PCB 四周底灯。复用固件内置灯效，Mac 只在状态改变时切换模式和参数，无需逐灯控制。使用本地 VIA 定义中的效果编号，实际观感需在 EM60 上确认。

| VIA 灯效 | 编号 | 按上游 QMK 算法预期的效果 |
| --- | --- | --- |
| [Pinwheel Val.](https://github.com/qmk/qmk_firmware/blob/master/quantum/rgb_matrix/animations/colorband_pinwheel_val_anim.h) | 9 | 保持选定颜色，三组明暗变化绕中心旋转 |
| [Spiral Val.](https://github.com/qmk/qmk_firmware/blob/master/quantum/rgb_matrix/animations/colorband_spiral_val_anim.h) | 11 | 单色明暗随角度和距离变化，可对比哪种流动更自然 |
| [Cycle Pinwheel](https://github.com/qmk/qmk_firmware/blob/master/quantum/rgb_matrix/animations/cycle_pinwheel_anim.h) | 18 | 彩虹色绕中心旋转 |

这些算法按灯珠坐标计算，长方形边缘的视觉速度可能不均匀。执行中已选用呼吸。

## PCB 底灯资料

用户确认灯光环绕 PCB 底部。[MetaKeebs EM60 产品页](https://metakeebs.com/products/em60-ec-pcb-v1)说明 V2 换成了 100 多颗超薄 LED，V1 使用较大的灯珠。网址保留 v1 字样，页面和[背面实拍](https://cdn.shopify.com/s/files/1/0742/7479/9873/files/DSC04638.jpg?v=1763911586)丝印均为 V2。照片中灯珠沿四边布置，[点亮效果](https://cdn.shopify.com/s/files/1/0742/7479/9873/files/DSC04591_1_1.png?v=1763911586)显示同一时刻不同位置可呈现不同颜色。实机 USB 标识和本地文件尚不能区分 V1 / V2，VIA V3 表示界面定义版本。若已有购买记录或背面照，可看板上 EM60% V2 丝印，或对照 V1 的 JST 与 V2 的薄型 Molex 接口。

[QMK 的左右渐变算法](https://github.com/qmk/qmk_firmware/blob/master/quantum/rgb_matrix/animations/gradient_left_right_anim.h)由固件按坐标计算每盏灯的颜色。Mac 选择内置灯效即可触发这类算法，任意分区或逐灯写色还需要固件向电脑提供相应接口。

Solodros 发布的 [EC Suit 定义](https://github.com/Solodros/via-keyboards/blob/master/v3/Solodros/ecsuit80.json#L451-L460)和 [RGB Spring R9 定义](https://github.com/Solodros/via-keyboards/blob/master/v3/Solodros/RGB-spring-R9.json#L897-L917)都把通道 6、字段 5 的选项映射到特定灯区。EM60 本地定义的同名字段只列出 0（全部灯珠）。没有证据说明其他数值是物理灯号，不建议通过修改 JSON 枚举灯号。本方案仅使用通道 3 的预设灯效。
