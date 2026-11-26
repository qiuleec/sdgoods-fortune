/*
 * 谷仓共创计划 · 谷仓 SDGOODS 开放平台基础工程
 * 应用层示例
 * https://github.com/SDGOODS/SDGOODS-ESP32S3
 *
 * Copyright (c) 2026 深圳希德创新网络有限公司 (SDGOODS)
 * 「谷仓共创计划」与「谷仓 SDGOODS 开放平台」项目、谷仓次元屏（谷仓电子徽章）设备，
 *   以及本基础代码的著作权与相关权利，均归深圳希德创新网络有限公司所有。
 * SPDX-License-Identifier: Apache-2.0
 *
 * 本文件属于应用层，以 Apache-2.0 发布：可自由商用、可闭源分发，
 * 只需保留本声明并携带 NOTICE 文件。详见 LICENSING.md。
 */

#pragma once

#include <stdbool.h>

/* 求签：圆屏中央立着一支背面朝上的签，摇一摇（累计 2 秒）或点一下屏幕出签 */

void ui_fortune_start(void);       /* 进入应用（本工程开机直入 / 控制中心退出后回此应用） */
void ui_fortune_poll(void);        /* 每帧推进：20ms 采一次陀螺仪 */
bool ui_fortune_is_open(void);     /* 电源键短按「一级返回」用：应用是否前台 */
bool ui_fortune_back(void);        /* 电源键短按「一级返回」：应用内先回退一级，返回 true = 已消费 */
void ui_fortune_close(void);       /* 退出应用：多应用模式下回启动器，单应用模式回到本应用 */
