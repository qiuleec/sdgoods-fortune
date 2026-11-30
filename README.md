[![中文](https://img.shields.io/badge/lang-中文-red)](README.md) [![English](https://img.shields.io/badge/lang-English-blue)](README_EN.md)

# 求签 · FORTUNE

> 谷仓次元屏（谷仓电子徽章）上的「摇一摇抽签」应用。**摇一摇 → 签条翻面 → 出签名**，附带一声上行琶音音效。

[![平台层: Apache-2.0](https://img.shields.io/badge/platform-Apache--2.0-blue.svg)](LICENSE)
[![应用层: Apache-2.0](https://img.shields.io/badge/apps-Apache--2.0-blue.svg)](LICENSING.md)

---

## 这是什么

一块 360×360 圆屏的随身徽章，平时显示一张**倒扣的签**（红签金框，中间一个「签」字）。拿着晃两秒，签条翻面、展开成一张签文卡，显示你的「签」：

| 待机 · 倒扣的签 | 出签 · 上上签 |
|---|---|
| ![待机](screenshot/app-idle.jpg) | ![出签](screenshot/app-drawn.jpg) |

签文分三档，共 **100 条**，随机不重复（不会连续抽到同一条）：

| 等级 | 英文注脚 | 条数 | 签语示例 |
|---|---|---|---|
| 上上签 | GREAT FORTUNE | 25 | 万事顺遂 · 心想事成 |
| 上签 | GOOD FORTUNE | 33 | 贵人相助 · 水到渠成 |
| 中签 | STEADY LUCK | 42 | 行稳致远 · 安之若素 |

卡片底部印的 `No.01`~`No.100` 是**固定签号**，与签文一一绑定——同一支签永远是同一个号，像真签筒里的一支竹签。号码写死在 `k_fortunes` 表里（`ui_fortune.c:103` 起），不是每次随机生成的。

---

## 怎么玩

| 操作 | 效果 |
|---|---|
| 摇动徽章（累计 2 秒） | 抽签：签条左右摆 → 翻面 → 展开成签文，播一声四音琶音 |
| 轻点屏幕 | 直接抽签（不用摇，演示 / 手边没空间时用） |
| 再摇一次 | 收签回背面，重新开始 |
| 电源键（短按一次） | 出签态 → 收签回待机；待机态 → 退出应用（多应用模式回启动器） |
| 顶部下滑 | 打开平台默认控制中心（音量 / 亮度 / 电池 / 关于 / 关机） |

摇动判定用的是板载 **QMI8658** 六轴 IMU 的陀螺仪。**零偏必须逐轴扣**：这颗 IMU 静止时三轴零偏各不相同（本机实测 x≈-10 / y≈+17 / z≈-1 dps），而合成模长几乎恒定在 36 左右——拿原始模长比阈值会「没动就显示正在摇」，拿模长减零偏又等于没扣（摇动时单轴增量几乎不改变模长）。扣完零偏后的净角速度带 **14/7 dps 回差**、350ms 停顿清零。

---

## 硬件与运行环境

| 项 | 要求 |
|---|---|
| 设备 | 谷仓电子徽章（ESP32-S3-R8 + 8MB PSRAM + 32MB Flash + 360×360 ST77916 圆屏 + CST816 触摸 + QMI8658 IMU） |
| ESP-IDF | **v5.5.x**（本工程在 v5.5.4 上验证） |
| 目标芯片 | `esp32s3` |
| 屏幕文案 | 全部 ASCII（`SHAKE TO DRAW` / `SHAKE AGAIN`），只有签文本身用中文子集字体 |

中文签文用的是 **子集字体**：`main/fonts/fortune_cn_22.c` 烘进 100 条签语用到的 **448 个汉字**（+ ASCII），`fortune_cn_26.c` 只烘等级用到的 3 个字加一张「签」字卡背。**改签语必须重新生成字体**，否则屏上是方框——生成参数写在两个字体文件的头部 `Opts:` 注释里。

---

## 编译与烧录

先按 [`docs/ENVIRONMENT.md`](docs/ENVIRONMENT.md) 配好环境（Python ≥ 3.8、ESP-IDF 5.5.x），然后：

```bash
python tools/check_env.py            # 环境自检，AI 第一步必跑
tools/build.sh                       # 编译（默认 build_pub）
tools/build.sh -B build_fortune      # 换一个构建目录（不要 rm -rf 旧目录）
tools/build.sh flash                 # 编译 + 烧录（引导层用 platform/prebuilt 预编译件）
tools/pack_app.py -i build_fortune/FORTUNE.bin -o dist   # 打包成可上架的纯应用镜像
```

**Windows 备注**：`components/sdgoods_launcher/tools/gen_app_info.py` 由 ninja 用裸 `python3` 调用，而 Windows 的 `python3` 常被 Microsoft Store 占位符劫持，会报 `Python was not found`。两种解法任选：把 Python 3.13 放进 PATH 且不用 Store 别名；或在构建目录里放一个 `python3.cmd` 转发到真实解释器，并把构建目录加进 PATH。

烧录只写应用分区（引导层与分区表用 `platform/prebuilt/` 里的官方预编译件）：

```bash
python -m esptool --chip esp32s3 -p <串口> -b 115200 \
  --before default_reset --after hard_reset write_flash \
  0x0 platform/prebuilt/bootloader.bin \
  0x8000 platform/prebuilt/partition-table.bin \
  0x10000 build_fortune/FORTUNE.bin
```

真机截图（设备通过 USB-Serial-JTAG 回传 LVGL 帧缓冲）：

```bash
python tools/screenshot_recv.py -p <串口> --caps          # 先问设备支持哪些
python tools/screenshot_recv.py -p <串口> -n 1 -t -o shot.jpg
```

---

## 发布到固件市场

谷仓开放平台（https://sdgoods.ai）的市场条目用开发者令牌 `sdg_` 直推单应用包：

```bash
export SDGOODS_API_BASE=https://sdgoods.ai/api
python tools/sdgoods_publish.py set-token "sdg_你的令牌"   # 只需一次，存在 ~/.sdgoods/

# ⚠️ 必须用 tools/pub.py 而不是直接跑 sdgoods_publish.py（原因见下）
python tools/pub.py mcp-whoami                             # 核对令牌账号
python tools/pub.py mcp-firmwares                          # 看自己已上架的记录
python tools/pub.py mcp-update <id> --file dist/FORTUNE_app.bin --version 1.0.2
python tools/pub.py mcp-upload --file dist/FORTUNE_app.bin \
    --name "求签" --category other --version 1.0.0 \
    --desc-zh "..." --shots shot1.jpg shot2.jpg
```

**为什么要 `tools/pub.py`**：平台前面的 Cloudflare 会按 User-Agent 封掉 Python `urllib` 的默认签名，直接跑 `sdgoods_publish.py` 会拿到

```
HTTP 403 {"title":"Error 1010: Access denied",
          "error_name":"browser_signature_banned"}
```

看着像令牌失效，其实换个 UA 立刻 200。`tools/pub.py` 只做两件事：给 `urllib.request.Request` 补一个正常 UA，然后原样调用 `sdgoods_publish.py` 的 `main()`，参数完全一致。它不改上游脚本本身，升级不会冲突。

另外两条实测经验：`mcp-submit` 对刚 `mcp-update` 过的记录会报「该固件已在审核队列中」——这是正常的，update 已经把它送回审核了；`mcp-download`（防砖核对刷机清单）在记录还处于审核中时返回 404。

---

## 目录结构

```
main/
├── apps/
│   ├── ui_fortune.c        # ★ 求签应用本体：状态机 / 摇动判定 / 翻面动画 / 签文渲染
│   ├── ui_fortune.h
│   ├── apps_registry.c     # 应用注册 + 电源键「一级返回」钩子（单应用直启形态）
│   └── app_template.c      # 新应用模板（派生时复制）
├── fonts/
│   ├── fortune_cn_22.c     # 签文子集字体（22px，签语两行）
│   └── fortune_cn_26.c     # 签文子集字体（26px，等级「上上签」）
├── patches/                # LVGL 裁剪补丁（configure 时幂等应用）
└── CMakeLists.txt          # SRCS 里挂应用与字体
components/                 # 平台层：驱动 / LVGL 移植 / 触摸 / 音频 / 外壳 / 子集字体（勿改）
components/sdgoods_launcher/# 平台层：多应用启动器 + 控制中心（勿改）
platform/                   # ★ 平台托管：分区表与预编译引导层，不要改
tools/                      # check_env / build / gen_fonts / screenshot_recv / pack_app ...
docs/                       # 环境、编译、架构、APP SDK、发布
```

---

## 实现要点

- **摇动判定**：`ui_fortune.c` 每 20ms 读一次 `sdgoods_hw_gyro()`，**逐轴减去标定到的零偏**后再合成净角速度；≥14 dps（连续 2 个采样确认）进入「正在摇」、<7 dps 退出，在摇时长累计满 `SHAKE_HOLD_MS`（2000ms）出签；停顿超 `SHAKE_GAP_MS`（350ms）进度清零。底部实时显示 `SHAKING 42%` 进度。
- **零偏标定**：进应用头 600ms 只采样不判定，之后安静时以 0.03 的系数慢跟踪（50Hz 下 τ≈0.7s），摇动中冻结；每次进入应用重新标定（设备可能换了摆放）。
- **出签后必须先安静再摇**：签文出来后要静止 600ms 以上（且净角速度 <7 dps）才解锁下一次摇动，否则手放回磁吸的轻碰就会把签收回去。
- **翻面动画**：签条宽度 `120→224`、高度 `200→224` 用 LVGL `lv_anim` 收缩展开，`on_shrink_ready()` 里渲染签文并发音效。
- **居中**：`apply_card_size()` 末尾会把 `translate_x` 清零——`lv_obj_align()` **不会清除**样式里的位移，不清零的话摇动残留的横向偏移会被带进出签态，看起来「出签不在正中」。
- **出签后不误触**：`ST_DONE` 状态只重置位移、不再驱动摆动，避免「出签后轻轻一晃就没了」。
- **音效**：`sdgoods_audio_sfx_chime()`（G5→B5→D6→G6 四音上行琶音，正弦+二次谐波，复用平台功放启停时序防爆音）。

---

## 与上游基工程的关系

本工程由 [SDGOODS/SDGOODS-ESP32S3](https://github.com/SDGOODS/SDGOODS-ESP32S3)（v1.0.49，commit `dae4676`）用 `tools/new_app_project.py` 派生为**单应用工程**：开机直入求签，没有主页 / 演示 / 启动台。平台层（`components/`、`platform/`）保持原样，改动集中在 `main/`。

派生后本工程新增 / 修改的部分：

- 新增 `main/apps/ui_fortune.c/.h`（应用本体）与 `main/fonts/fortune_cn_22/26.c`（签文子集字体）
- `main/apps/apps_registry.c`：注册求签为唯一应用，并**补回电源键「一级返回」钩子**（`sdgoods_set_power_short_handler`）——派生工程默认不带这个钩子，缺了会「按一下电源键就退出并熄屏」
- 首页导航全部指向本应用；`ui_fortune_close()` 在多应用模式下走 `sdgoods_multi_app_exit_to_launcher()`，不再原地打转

---

## 许可证与商标

平台层与应用层统一以 **Apache-2.0** 发布：商业 / 非商业均免费，可修改、可闭源分发（见 [LICENSE](LICENSE)、[LICENSING.md](LICENSING.md)）。

> [!IMPORTANT]
> 代码许可**不含商标**。`SDGOODS`、谷仓、谷仓次元屏等名称与标识不在授权范围内（见 [TRADEMARK.md](TRADEMARK.md)）。

第三方组件与字体归属见 [NOTICE](NOTICE)。

---

## 致谢

- [LVGL](https://lvgl.io/) · [ESP-IDF](https://github.com/espressif/esp-idf) · [Noto Sans SC](https://github.com/notofonts/noto-cjk) · [Source Han Sans](https://github.com/adobe-fonts/source-han-sans) · [gifdec](https://github.com/lecram/gifdec)
- 基工程：[SDGOODS/SDGOODS-ESP32S3](https://github.com/SDGOODS/SDGOODS-ESP32S3)（© 深圳希德创新网络有限公司）
