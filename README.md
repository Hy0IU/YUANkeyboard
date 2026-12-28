# YUANkeyboard

YUANkeyboard 是一款 macOS 应用，通过 EM60 键盘四周的底灯显示 Codex Desktop 的任务状态。浅蓝色呼吸表示任务正在执行，琥珀色呼吸表示需要交互，绿色和红色分别表示完成和异常。

应用支持同时跟踪多个会话，直接调用键盘固件内置的灯效，无需刷写固件或修改键位。

[下载 v0.1.4 · Apple Silicon](https://github.com/Hy0IU/YUANkeyboard/releases/download/v0.1.4/YUANkeyboard-0.1.4-macOS-arm64.zip) · [版本说明与校验文件](https://github.com/Hy0IU/YUANkeyboard/releases/tag/v0.1.4) · [从源码构建](#构建测试与性能)

![YUANkeyboard 概览，显示键盘连接、当前灯效、后台和登录项状态](docs/overview.png)

> 从 v0.1.5 起支持 Agent 创建的独立会话及重启后恢复等待状态。上方的 v0.1.4 下载包暂不包含这两项功能。

## 兼容性

| 项目 | 要求 |
| --- | --- |
| Mac | Apple Silicon，macOS 15 或更高版本。已在 macOS 15.8.2 上测试 |
| 键盘 | 有线 EM60，USB 设备名为 Solodros EC BM60，VID/PID 为 `5594:0005`，VIA 协议版本为 12 |
| 客户端 | Codex Desktop，暂不支持 Codex CLI 或其他 Agent |

不同批次的 EM60 可能采用不同的 PCB 和固件。可在 macOS「系统信息」的「USB」列表中核对设备名称、厂商 ID 和产品 ID。其他硬件组合的兼容性尚未验证。

## 安装与使用

1. 下载并解压 ZIP，将 `YUANkeyboard.app` 拖到「应用程序」文件夹。发布包使用本地临时签名，未经 Apple 公证，macOS 可能阻止直接打开。也可以[从源码构建](#构建测试与性能)。
2. 通过 USB 连接键盘。首次使用 Codex Desktop 时，先运行一次任务，让客户端创建本地会话目录。
3. 打开 YUANkeyboard，在「概览」中点击「启用后台」，确认 EM60 已连接且 Codex 事件源正在监听。
4. 在 Codex Desktop 中开始一轮新任务。使用默认设置时，键盘底灯会开始浅蓝色呼吸。此时可以关闭设置窗口，后台会继续运行。

### 默认灯效

| 任务状态 | 键盘底灯 |
| --- | --- |
| 执行中 | 浅蓝色呼吸，亮度 60% |
| 等待交互 | 琥珀色呼吸，亮度 80% |
| 执行完成 | 绿色常亮 5 秒，随后显示其他任务的灯效或恢复原有灯光 |
| 执行异常 | 红色常亮 10 秒，若仍未读，转为约 24% 亮度的红色呼吸 |
| 空闲 | 恢复应用接管前的灯效。原先关闭的底灯会再次熄灭 |

### 多个会话同时运行时

应用分别跟踪手动创建的会话和 Agent 创建的独立桌面会话。内部子任务和自动审查不会单独触发灯光。整圈底灯显示优先级最高的状态。优先级从高到低为 **等待交互 > 执行异常 > 刚完成（常亮） > 执行中 > 空闲**。

例如，会话 A 和 B 同时运行时，底灯显示浅蓝色呼吸。B 先完成，底灯会变为绿色并常亮 5 秒，然后恢复浅蓝色呼吸，表示 A 仍在运行。B 的未读提醒只保留在「会话」中，不再触发灯光。异常提醒转入呼吸阶段后，仍优先于执行中状态。

常亮阶段结束后，应用会根据 Codex 的已读记录清除对应提醒。也可以在「会话」中手动清除单条状态或所有完成和异常提醒。清除状态不会中止 Codex 任务。

### 自定义与预览

在「灯效」中选择任务状态，点击「实机预览」。调整颜色、拖动滑块或直接输入数字时，键盘会同步更新。点击「停止预览」可恢复当前任务的灯效，窗口会保留尚未保存的改动。点击「保存设置」后，新配置才会用于后续联动。

![执行完成的灯效设置，可调整颜色、亮度和常亮时长](docs/lights.png)

- 亮度和呼吸速度可输入 0 至 100 的整数。速度百分比对应固件参数，实际呼吸周期取决于键盘固件。
- 完成和异常的常亮时长可分别设置为 1 至 60 秒。完成提醒仅常亮，默认 5 秒。升级会保留已保存的时长。
- 执行和等待状态的预览在最后一次调整后持续 10 秒。完成预览在设定的常亮时长结束后自动停止。异常预览先常亮，再呼吸 6 秒。

## 后台与登录项

在「概览」中打开「登录时自动启动」，即可在登录 Mac 后自动运行灯效后台，设置窗口不会弹出。此选项默认关闭。如果 macOS 要求批准，点击「打开系统设置」，在「登录项与扩展」中允许后台活动。

| 操作 | 效果 |
| --- | --- |
| 关闭设置窗口 | 结束预览，退出设置进程，后台继续联动 |
| 暂停联动 | 恢复原有灯效，继续跟踪会话。使用 VIA 手动调灯前可先暂停联动 |
| 停止后台 | 恢复原有灯效并退出后台。已开启的登录项仍会在下次登录时启动后台 |
| 关闭登录时自动启动 | 取消登录项。若系统同时停止了后台，可点击「启用后台」继续使用 |

卸载时，先关闭「登录时自动启动」并停止后台，再将应用移到废纸篓。

## 常见问题

**关闭窗口后，怎样确认应用还在运行？**

在「活动监视器」中搜索 `yk-core`，或重新打开 YUANkeyboard 查看「概览」。`YUANkeyboard` 是设置窗口的进程名，关闭窗口后会退出。后台不显示菜单栏或 Dock 图标。

**键盘已连接，为什么没有灯光？**

先在「灯效」中使用「实机预览」。如果预览也不亮，请检查 VIA 的灯光总开关、亮度和自动熄灯时间。应用会保留键盘原有的自动熄灯设置。

如果预览正常，请在「概览」中检查联动是否已暂停、Codex 事件源是否就绪。若事件源未就绪，先在 Codex Desktop 中运行一次任务，再停止并重新启用后台。后台启动时会检查最近更新的 64 个会话日志，恢复仍在执行或等待回答的任务。范围之外的会话可能要等到出现新活动后才会显示。

**为什么有些审批请求或工具报错没有触发提醒？**

应用识别 Codex Desktop 的阻塞式提问、计划模式提问和异步提问。异步提问发出后，即使 Agent 继续执行，底灯也会保持琥珀色呼吸。系统的送达回执不会解除提醒。应用按会话和调用 ID 匹配回答，所有待答提问都收到回复后，才会恢复其他任务的灯效。任务结束或中断会清除该任务的等待状态。

重启时只恢复尚未结束的任务及其待答提问，已完成或中断的任务不会再次亮灯。未写入会话记录的权限审批无法识别。单次工具报错也不会触发任务异常灯。

**已经查看了回复，为什么提醒还在？**

只有已读记录与本轮任务匹配时，应用才会自动清除提醒。如果 Codex 尚未同步已读记录，或客户端更新后记录格式发生变化，可在「会话」中手动清除提醒。

## 数据与隐私

- **会话事件**　后台读取 `$CODEX_HOME/sessions`（默认 `~/.codex/sessions`）中的 Codex Desktop 会话记录。启动时从近期日志末尾回溯到任务边界，运行期间只处理新增记录。记录可能包含对话正文，应用只提取判断状态所需的字段，不另存正文，不上传数据，也不修改 Codex 配置或 hooks。
- **已读状态**　后台以只读方式查询 Codex 本地数据库 `state_5.sqlite` 中的 `thread_read_receipts` 表。会话状态和提醒只保存在内存中，后台重启后会根据 Codex 的本地日志重新判断当前状态。
- **本地文件**　`~/Library/Application Support/YUANkeyboard` 存放灯效配置、通信套接字、锁文件和原始灯效快照。若后台意外退出，重启后仅在 Mac 未重启且 USB 设备实例仍匹配时尝试恢复灯效。

## PCB 底灯与硬件支持

EM60 的底灯沿 PCB 四周分布。YUANkeyboard 通过 VIA 统一设置整圈灯光的颜色、亮度、速度和模式，呼吸动画由键盘固件生成。

[MetaKeebs 的 EM60 产品页](https://metakeebs.com/products/em60-ec-pcb-v1)列出了 V1 和 V2 的硬件差异。[V2 背面照片](https://cdn.shopify.com/s/files/1/0742/7479/9873/files/DSC04638.jpg?v=1763911586)展示了灯珠布局和 `EM60% V2` 丝印，[点亮照片](https://cdn.shopify.com/s/files/1/0742/7479/9873/files/DSC04591_1_1.png?v=1763911586)展示了环绕底光。可通过 PCB 丝印辨认硬件版本。实测设备的 USB 标识不足以判定它属于 V1 还是 V2。VIA V3 中的版本号表示界面定义格式。

### 整圈灯效与单颗 LED 控制

以 [QMK 的左右渐变算法](https://github.com/qmk/qmk_firmware/blob/master/quantum/rgb_matrix/animations/gradient_left_right_anim.h)为例，固件会根据每颗灯珠的坐标计算颜色。电脑只需选择对应模式，就能让不同位置显示不同颜色。若要从电脑任意指定某一颗灯珠的颜色，还需要固件提供逐灯寻址接口。实测 EM60 的 VIA 定义中未发现此类接口。

<details>
<summary>查看 VIA 协议、实测读数与只读查询方法</summary>

应用通过 Raw HID 接口与键盘通信，Usage Page 为 `0xFF60`，Usage 为 `0x61`，收发报告各 32 字节。后台使用 VIA RGB Matrix 通道 3 临时调整灯效，不发送保存到键盘的 `SAVE` 命令，也不监听按键。相关实现见 [设备控制代码](core/device.c)、[QMK Raw HID 文档](https://docs.qmk.fm/features/rawhid)、[VIA 菜单规范](https://www.caniusevia.com/docs/custom_ui/)和 [QMK VIA 实现](https://github.com/qmk/qmk_firmware/blob/master/quantum/via.c#L665-L747)。

应用使用常亮（编号 1）和呼吸（编号 5）两种模式。以下是测试固件在 VIA 中提供的其他灯效，供开发者参考。具体表现取决于固件实现和 LED 布局。

| VIA 灯效 | 编号 | 按上游 QMK 算法预期的效果 |
| --- | --- | --- |
| [Pinwheel Val.](https://github.com/qmk/qmk_firmware/blob/master/quantum/rgb_matrix/animations/colorband_pinwheel_val_anim.h) | 9 | 保持选定颜色，三组明暗变化绕中心旋转 |
| [Spiral Val.](https://github.com/qmk/qmk_firmware/blob/master/quantum/rgb_matrix/animations/colorband_spiral_val_anim.h) | 11 | 单色明暗随角度和距离变化，形成螺旋效果 |
| [Cycle Pinwheel](https://github.com/qmk/qmk_firmware/blob/master/quantum/rgb_matrix/animations/cycle_pinwheel_anim.h) | 18 | 彩虹色绕中心旋转 |

实测 EM60 的 VIA 定义中，通道 6 的指示灯区域只列出“全部灯珠”。其他键盘的区域编号不能直接用作 EM60 的灯珠地址。键位矩阵的行列数也无法用于推算 LED 数量。

下表记录了一块测试键盘在应用接管前的读数。亮度、灯效、速度和自动熄灯时间会随设备配置变化。请求前缀使用十六进制，其余字节补零。

| 查询项 | 请求前缀 | 实测示例 |
| --- | --- | --- |
| VIA 协议版本 | `01` | `0x000C` |
| RGB 亮度 | `08 03 01` | 0 / 255 |
| RGB 灯效 | `08 03 02` | 4（左右渐变） |
| 灯效速度 | `08 03 03` | 42 |
| 色相、饱和度 | `08 03 04` | 180、163 |
| 灯光总开关 | `08 05 01 00` | 1（开启） |
| 自动熄灯时间 | `08 08 21` | 10 分钟 |
| 指示灯常亮 | `08 06 01` | 0 |
| Caps Lock、Layer 0 指示灯效果 | `08 06 03 01`、`08 06 03 03` | 均为 0 |

在项目根目录运行以下命令，可读取所连接键盘的协议版本和灯光参数。[查询工具](em60-read.c)只发送读取请求。

```sh
make build/read
./build/read
```

</details>

## 构建、测试与性能

在 macOS 上安装 Xcode Command Line Tools 后，运行以下命令。

```sh
git clone https://github.com/Hy0IU/YUANkeyboard.git
cd YUANkeyboard
make app
open build/YUANkeyboard.app
```

设置界面使用 Swift 和 AppKit，后台使用 C 和 IOKit。两个进程通过本地套接字通信，只有后台操作键盘。后台通过文件系统通知跟踪会话，对最近的 64 个日志文件额外监听写入。其他文件的通知可能延迟。后台最多同时保留 96 条会话状态，达到上限时优先移除最早结束的记录。

- **自动化测试**　运行 `make check`。测试需要 Python 3，使用隔离目录和模拟设备，无需连接键盘或修改 Codex 配置。
- **资源占用**　[初版实测记录](reports/verification.md)包含后台空闲时的内存采样和测试条件。[原型对比](benchmarks/idle/README.md)记录了不同界面方案的空闲开销。
- **实机测试**　先停止 YUANkeyboard 后台并退出 VIA，再运行以下命令。测试会短暂切换键盘灯效，并核对测试前后的灯光读数。

```sh
make build/yk-core build/read
PYTHONDONTWRITEBYTECODE=1 python3 tests/integration.py build/yk-core --usb
```

## 致谢

使用键盘灯光显示 Agent 任务状态的设计灵感来自 [maicong-huazuqi](https://github.com/deming0901-commits/maicong-huazuqi)。
