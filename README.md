# APRSlocusBOX · AI Passport

把 FoloToy AI Passport 变成 [APRSlocus](https://github.com/dariondong/APRSLocus) 的**外接显示屏**：
手机在包里，抬手就能看到「下次上报倒计时、心率 / 里程 / 步数、附近台站、未读与事件」。

本仓库基于 [FoloToy AI Passport](https://gitee.com/FoloToy/ai-passport)（MIT）构建，
在 `feature/aprslocusbox` 分支上实现该应用；`main` 保持上游基线。

> 设备端不发射、不联网。它只做「一块屏 + 三个键」：手机经 **USB 串口** 或 **BLE 串口**
> 把状态推过来，设备按 `APRSlocusBOX` 行协议应答配置与事件。射频与 APRS-IS 全部留在手机上。
> ESP32-C3 没有经典蓝牙 SPP，所以无线走 **BLE NUS**（Nordic UART Service）；USB 线保留作回退与刷机。

## 界面

石墨深色底 + 单一琥珀强调色，细线分隔、无卡片堆叠、数字优先；中文使用按界面文案
裁剪的 Noto Sans CJK 子集字体（SIL OFL 1.1）。屏幕 240 × 320，竖屏。

| 页面 | 内容 |
| --- | --- |
| **仪表** | 呼号/SSID、定位状态、手机速度/航向/海拔、**下次上报倒计时**（琥珀大数字；本地独立定时器逐秒递减，手机每次 `TEL next` 到达按到达时刻重新校准）、心率、手机电量、本次/累计里程、今日步数、定位精度、未读角标 |
| **位置** | 手机 `POS` 喂入的位置：Maidenhead 网格（大数字）、纬度/经度/海拔/速度/航向、新鲜度（`N 秒前`）；60 秒未更新即失效 |
| **雷达** | 以自己为圆心的友台罗盘：同心圆 + 方位/距离光点 + 旋转扫描线；量程默认按最远台站自动（1/2/5 档），也可用 `CFG radar=<km>` 固定（0=自动，1–500）；`↑↓` 切换信标，下方显示呼号/距离/方位/年龄/备注，`OK` 进入详情 |
| **附近台站** | 最近一轮 `NEAR` 列表（最多 8 条），距离 / 方位 / 年龄 / 备注；`OK` 进入台站详情 |
| **事件记录** | 命令数 / 配置改动 / 错误数 + 最近事件（`USB`、`CFG`、`MSG`、`FIX`、`SAY`、`ERR`…） |
| **设置** | 亮度、自动变暗、变暗亮度、息屏、提示音、音量、附近页/事件页开关、蓝牙开关与状态、恢复默认、关于 |

浮层：台站详情、关于（固件/型号/协议/USB/运行时间/内存/设备电量）、手机 `SAY` 留言横幅。

- 仪表页倒计时：`TEL next=N` 到达时以设备收到时刻为锚点，界面用 200ms 独立定时器按整秒
  递减；两次 `TEL` 之间不依赖手机刷新（不会每 5s 跳一次），每次新的 `next` 到达即按到达
  时刻重新校准；`next=-1` 显示「手动」。不带 `next` 的 `TEL` 不会改锚点。

### 三键交互

| 操作 | 行为 |
| --- | --- |
| 短按 ↑ / ↓ | 列表页（雷达 / 附近 / 事件 / 设置）：移动选中项 / 滚动（雷达=切换信标、附近=切换台站、事件=滚动、设置=选项）；仪表 / 位置页：无动作 |
| 长按 ↑ / ↓ | **上一页 / 下一页**（所有页面；浮层或留言打开时不响应） |
| 短按 OK | **确认 / 进入**：台站详情（雷达 / 附近）、调整设置 / 蓝牙开关（设置）；其余页无动作 |
| 长按 OK | **返回 / 主页**：关闭台站详情、关于浮层；列表页回仪表页 |

- 翻页放在**长按 ↑/↓**，短按 ↑/↓ 只做本页的事：雷达里切换信标、附近里切换台站、
  事件里滚动、设置里选项目，不会和翻页互相抢。仪表/位置页短按 ↑/↓ 无动作。
- 浮层（台站详情、关于）只认 **OK**（短按或长按）关闭，上下键不会误关。
- 按键由固件按 `PRESS` / `RELEASE` 自行判定（松手即响应）：不依赖组件的 `SINGLE_CLICK`（有约 180ms 延迟），
  快速连按两下也不会被合并成 `DOUBLE_CLICK` 而丢失。
- 黑屏或变暗时，第一次按键只负责唤醒屏幕：黑屏唤醒会吞掉整个手势，不执行页面动作。

## 串口协议兼容

设备实现 [APRSlocusBOX 行协议](https://github.com/dariondong/APRSLocus/blob/main/docs%2Fbox-protocol.md)，
手机端 `APRSlocus` 的「设备 → APRSlocusBOX」页面可直接管理本设备：

- **传输**：USB CDC（ESP32-C3 原生 USB Serial/JTAG）或 **BLE NUS 串口**（广播名 `APRSlocusBOX`，
  服务 `6E400001-B5A3-F393-E0A9-E50E24DCCA9E`，写特征 `6E400002-…`，通知特征 `6E400003-…`；
  固件把 ATT MTU 定在 185，按 MTU 分片收发、按行重组）。两条链路共用同一套协议与状态，
  回复按来源通道返回；USB 与蓝牙可同时连接。UTF-8 明文行，`\n` 结尾、`\n`/`\r` 断行；
  单行 ≤ 159 字节；空行忽略；密码类值（本应用没有）回 `***`。
- **无握手**：连上后手机只发 `CFG` 回读；设备逐行回 `CFG key=value`。
- **节流**：手机每 5 秒发 `APP` + `TEL`，每 15 秒发 `NEAR`，喂位置时每 15 秒发 `POS`；
  这些数据行**不回执**，避免刷满手机日志。
- **位置新鲜度**：`POS` 超过 60 秒未更新时，设备自行作废该位置并记一条事件（协议要求固件判断）。

### 手机 → 设备

| 命令 | 行为 |
| --- | --- |
| `CFG` / `CFG?` | 回读全部配置，逐行 `CFG key=value` |
| `CFG key=value` | 校验后保存到 NVS，回 `OK` + `EVT CFG key`；未知键回 `unknown key <k>`，值非法回 `EVT ERR bad-value <k>` |
| `POS lat lon [alt] [spd] [crs]` / `POS OFF` | 记录手机喂来的位置（米 / m/s / 度，中间项不能跳过）；显示在「位置」页 |
| `APP spd crs alt fix is_up unread` | 手机状态；未知值用 `-1`；未读增长会记 `MSG` 事件并响提示音 |
| `TEL k=v …` | 增量合并遥测（`hr/bat/trip/odo/next/ival/step/acc/guard`），不认识的键忽略 |
| `NEAR 0` / `NEAR total idx call dist brg age [comment]` | 附近台站；收到 `idx == total` 才提交整轮，半截列表不会上屏 |
| `SAY <text>` | 顶部横幅显示一行字（4.5 秒或任意键关闭），回 `OK` |
| `CLEAR` | 清空台站列表，回 `OK` |
| `TEST` | 回 `selftest OK` |
| `REBOOT` | 回 `OK` 后重启（会重新枚举 USB） |
| `BEACON` / `STATUS` / `NET` | 本机无射频、无 APRS-IS：如实回 `EVT ERR no-radio` |

### 设备 → 手机

`CFG key=value`（配置回读）、`EVT <KIND> [text]`（事件：`ERR` 等）、`OK`、`unknown …`、
`usage: …`、`selftest OK`、`[boot] APRSlocusBOX <版本>`（USB 连上时发一次）。

### 配置键（`CFG` 回读约 13 行，手机端可逐项编辑）

| 键 | 含义 | 默认 | 范围 |
| --- | --- | --- | --- |
| `call` | 呼号主体（大写字母/数字） | `BG7LZQ` | 0–7 字符 |
| `ssid` | SSID 后缀 | `9` | 0–15 |
| `name` | 顶栏显示名 | `APRSlocusBOX` | ≤ 20 字节 |
| `bright` | 背光 | `100` | 20–100 |
| `dim` | 无操作变暗延时（秒，0=不变暗） | `60` | 0–3600 |
| `dim_pct` | 变暗后亮度 | `15` | 0–40 |
| `sleep` | 无操作息屏延时（秒，0=不息屏） | `120` | 0–3600 |
| `beep` | 提示音开关 | `1` | 0/1 |
| `beep_vol` | 提示音音量 | `60` | 0–100 |
| `page_near` | 显示「附近台站」页 | `1` | 0/1 |
| `page_evt` | 显示「事件记录」页 | `1` | 0/1 |
| `ble` | 蓝牙（BLE 串口）开关；关闭后不启动 BLE | `1` | 0/1 |
| `radar` | 雷达固定量程（km）；`0` = 按最远台站自动 | `0` | 0–500 |

## 目录结构

```text
main/box_cfg.[ch]        配置键表、校验、序列化、NVS 无关的持久化回调     （纯逻辑）
main/box_state.[ch]      运行时状态、事件环形缓冲、NEAR 整轮提交        （纯逻辑）
main/box_proto.[ch]      行协议解析 / 回行 / 错误语义                   （纯逻辑）
main/box_utf8.[ch]       UTF-8 截断、校验、码点读写                      （纯逻辑）
main/box_text.[ch]       字形覆盖净化 + 数值格式化                      （纯逻辑）
main/box_ui_strings.[ch] 全部界面与事件文案（字体子集按这份清单裁剪）
main/box_ui.[ch]         LVGL 界面：四页 + 浮层 + 三键交互
main/box_font_coverage.* 字体覆盖表（由脚本生成）
main/box_link.[ch]       行协议链路：USB Serial/JTAG + 回复路由（带协议互斥锁）
main/box_ble.[ch]        BLE NUS 外设（NimBLE）：广播、GATT 收发、分片通知
main/box_store.[ch]      NVS 持久化
main/box_beep.[ch]       ES8311 提示音（懒初始化，失败不影响主流程）
main/main.c              启动顺序、按键队列、息屏/变暗、状态锁
assets/fonts/            中文字形子集（12/16/20 px）+ 数字子集（48 px）与 OFL 许可
tools/gen_box_fonts.py   字体与覆盖表生成脚本
tests/test_box_*.c       协议 / 配置 / 状态 / UTF-8 / 字体覆盖的主机测试
```

界面文案集中在 `main/box_ui_strings.c`（中文）；英文默认构建使用同一枚举的
`main/box_ui_strings_en.c`（`-D BOX_UI_LANG_EN=ON`，见下）。新增中文文案后重新运行
`python3 tools/gen_box_fonts.py` 生成字体，`tests/test_box_font_coverage.c` 会拦住漏字
（中英文各跑一次）。`tools/check_ui_text_fit.py` 用生成字体的真实 advance 核对固定文案
像素宽度与标签宽度（中文 / 英文都查），避免小屏上出现截断或叠字。

动态文本（台站备注、手机留言）会先经过 `box_text_sanitize()`：超出 GB2312 一级字库或
字体子集的字符替换为 `?`，保证屏幕上不会出现空白/豆腐块。

## 构建与验证

上游要求 ESP-IDF **5.5.3**、目标 `esp32c3`。本仓库的云端构建（GitHub Actions
`.github/workflows/build-firmware.yml`）用官方容器完成编译与合并镜像校验：

```bash
# 本地完整门禁（需要已激活的 ESP-IDF 5.5.3）
./tools/validate.sh              # 静态检查 + 主机测试 + 中文默认固件编译与校验
./tools/validate.sh --static     # 只跑仓库检查与主机测试
./tools/validate.sh --firmware   # 只编译中文默认固件（build/APRSlocusBOX-full.bin）
./tools/validate.sh --firmware-en # 只编译英文默认固件（build-en/APRSlocusBOX-full.bin）
```

云端产物：`Build firmware` 工作流（`workflow_dispatch` 可手动触发）有两个并行 job：
- `build`（中文默认）：artifact `aprslocusbox-<分支>` 里 `build/APRSlocusBOX-full.bin`，
  即可从 `0x0` 烧写的合并镜像；归档目录 `build/firmware/<sha256>/` 另有 ELF/MAP 与 `manifest.json`。
- `build-en`（英文默认，供海外站）：artifact `aprslocusbox-en-<分支>` 里
  `build-en/APRSlocusBOX-full.bin`；仅通过 `-D BOX_UI_LANG_EN=ON` 替换文案表，不覆盖中文构建。

### 刷写

```bash
# 合并镜像从 0x0 整片写入（示例端口按实际枚举替换）
esptool.py --chip esp32c3 -p /dev/ttyACM0 write_flash 0x0 APRSlocusBOX-full.bin
```

合并镜像在 NVS 区间是 `0xFF`，**不保证保留已有配置**：刷写后呼号、亮度等设置会回到默认值。
刷写在获得用户明确同意后再执行。

## 连接手机端

需要在手机 **APRSlocus** 的「设置 → 设备 → APRSlocusBOX」里绑定：

- **USB**：用 OTG 数据线连接，扫描后选择 `USB JTAG/serial debug unit · CDC-ACM`（`303a:1001`）。
- **BLE**：扫描后选择 `APRSlocusBOX`（无需系统配对）。手机端需包含 `feature/box-ble` 分支的
  BLE 盒子传输支持（`com.aprslocus/blebox` 独立通道；TNC 的 BLE 链路不受影响）。
- 扫描 BLE 需要蓝牙运行时权限（Android 12+ 的「附近设备」）；首次连接会请求一次。
- 设备配置 `CFG` 回读后即可在手机端逐项编辑；USB 与 BLE 任一通道都能管盒子。
- 设备「设置」页有 **蓝牙** 项：实时显示 `启动中 / 等待连接 / 已连接 / 失败 N / 已跳过 N / 关`，
  OK 切换开关；失败或上次被安全模式跳过时按 OK 会重试。对应配置键 `CFG ble=0/1`。

## 启动诊断与 BLE 安全模式

- 开机阶段会写入 RTC 保留内存：1 入口 / 2 I2C / 3 NVS / 4 按键 / 5 电池与提示音 / 6 UI /
  7 链路 / 8 进入 BLE / 9 NimBLE 初始化 / 10 GATT + host 任务 / 11 BLE 已广播 /
  12 NimBLE 同步/广播失败 / 13 BLE 初始化失败（NimBLE、GATT 或任务创建）。
  稳定运行 5 秒且 BLE 就绪（11）、已跳过（7）或已关闭（7）才记为完成（90）；
  失败阶段（12/13）不会被覆盖，留待下次开机显示。
- 若上一次启动停在 1–89，开机页会用红字显示「上次启动停在第 N 步」，之后照常进界面。
- BLE 安全模式：若上次停在 BLE 阶段（8–13），下一次启动会跳过 BLE（只跑界面 + USB），
  并在开机页显示上次的阶段号；设置页「蓝牙」显示 `已跳过 N`，按 OK 可重试；再次重启也会重试。
  `BOOT_MAGIC` 随固件版本递增，首次刷入新固件时旧 RTC 记录不会触发跳过。

## 已知限制（真机验证前）

- 设备没有射频与 APRS-IS：`BEACON` / `STATUS` / `NET` 一律回 `EVT ERR no-radio`（这是产品定位，不是缺陷）。
- 手机端盒子页的 `link/host/port/bsec/gps/pass` 等 APRS-IS 相关键本应用不提供，页面显示 `—`。
- 提示音依赖 ES8311 初始化成功；失败时静默降级。
- 所有设备行为（串口枚举、DTR/RTS 打开、屏幕观感、按键手感、提示音）尚未在真机验证。
- **BLE 链路**（固件 NUS 外设 + 手机端 BLE 盒子传输）尚未完成真机联调：
  首次连接时序、MTU 协商、通知订阅与重连需要在真机确认。
- 真机联调记录（三条根因均已修复）：
  1. 「已跳过 8」：`ble_npl_event_init()` 早于 `nimble_port_init()`（NPL 函数表与 event
     内存池尚未建立）→ stage 8 复位。0.1.6 已把事件初始化移到 `nimble_port_init()` 之后。
  2. 「失败 12」：广播参数误用了连接间隔宏 `BLE_GAP_INITIAL_CONN_ITVL_MIN`（24）当广播间隔，
     `ble_gap_adv_validate()` 要求 `>= 0x20`，返回 `BLE_HS_EINVAL`。0.1.7 改为 0（栈默认值），
     并把失败错误码也显示出来（`失败 阶段/错误码`）。
  3. 「连上后读取配置读不到」：`box_ble_send_line()` 在临界区里提前置
     `s_tx_event_queued=true`，`tx_schedule()` 因此判定"已排队"而从不向 NimBLE 事件队列投递
     通知事件 → 蓝牙方向能收不能发（连 `[boot]` 横幅都发不出去）。0.1.8 去掉提前置位，
     由 `tx_schedule()` 统一投递。
  4. 「运行中 task_wdt：IDLE(CPU 0) 未喂狗，当前任务 esp_timer」（v0.1.9 审核反馈）：
     固件没有任何自己的长 esp_timer 回调；`esp_timer` 任务里的负载来自三处——按键组件
     5ms 轮询（含 ADC 读取与 `on_key`）、esp_lvgl_port 的 5ms LVGL tick、以及 NimBLE 默认
     挂在 esp_timer 上的 host/LL callout。0.1.11 的处置（见 `sdkconfig.defaults`）：
     - `CONFIG_BT_NIMBLE_USE_ESP_TIMER=n`：NimBLE callout 改回 FreeRTOS 定时器（Tmr Svc），
       不再进 esp_timer 任务；
     - `CONFIG_ESP_TIMER_TASK_STACK_SIZE=8192`：默认 3584 B 对按键/ADC/tick/callout 偏紧
       （仓库参考 `docs/reference/y2lin` 的同款经验）；
     - 按键轮询 5ms→10ms、LVGL tick 5ms→10ms，callback 负载减半；
     - `on_key` 内不再打日志/做唤醒日志（只消费守卫 + 入队）；
     - 启动 5s 稳定后打印一次 `栈余量: esp_timer=… taskLVGL=… nimble_host=…`，供再出现时
       对照；仍未真机复现确认根因，若再触发请把完整串口日志与 `栈余量` 行发回。
  设置页「蓝牙」会显示 启动中/等待连接/已连接/失败 N/已跳过 N，便于继续验证。
- 手机端 BLE 盒子传输目前只做了 Android 编译；未新增 iOS 原生实现（iOS 端仍只能 USB / SPP 设备）。

## 许可

- 本仓库基于上游 [ai-passport](https://gitee.com/FoloToy/ai-passport)，MIT License。
- 内嵌中文字体子集来自 Noto Sans CJK SC，SIL Open Font License 1.1
  （全文见 [`assets/fonts/OFL.txt`](assets/fonts/OFL.txt)）。
- 串口协议与手机端交互定义来自 [APRSLocus](https://github.com/dariondong/APRSLocus)（GPLv3），
  本固件是独立实现、不包含其代码。
