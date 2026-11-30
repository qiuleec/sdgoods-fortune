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

/*
 * ui_fortune.c —— 「求签」（Fortune Stick）
 *
 * 交互：
 *   1. 待机：圆屏中央立着一支**背面朝上**的签（红底金框，只印一个「签」字），
 *      底部提示 SHAKE TO DRAW；
 *   2. 摇一摇：签条跟着左右摆动，底部显示进度（SHAKING xx%）。
 *      板载 QMI8658 陀螺仪累计「正在摇」的时长，摇满 SHAKE_HOLD_MS 即出签；
 *      中途停顿不超过 SHAKE_GAP_MS 不清零，超过则进度重来；
 *   3. 出签：签条沿竖直轴「翻面」（宽度收到 6px 再展开）并放大，签文淡入；
 *   4. 再摇一次换一支（连抽不会重复同一条）；点一下屏幕也能直接抽（手边不方便摇时兜底）。
 *   5. 顶部下滑照常出控制中心（sdgoods_app_shell 负责，本应用不重复实现）。
 *
 * ⚠️ 传感器零偏（实测，别再往上抬门限）：
 *    静止时三轴读数 -10 / 21 / -1，合成模长恒为 23 dps（是零偏，不是噪声），
 *    而单轴输出上限只有 64（CTRL2=0x15 实配 ±32 dps 档，平台 GYRO_SCALE 却按 ±64 换算，
 *    读数被放大一倍）。⇒ 门限必须落在 23..64 之间：
 *      · 阈值 ≥70 物理上永远达不到（曾经写 110，结果「摇不出来」）；
 *      · 回差下限低于 23 则永远退不出「正在摇」状态（曾经写 14，同样摇不动）。
 *
 * ⚠️ 字体：本应用的中文签文用的是**自带子集字体** main/fonts/fortune_cn_{22,26}.c，
 *    只包含本文件里出现过的字（平台层 cn_font_* 只有 14/16 号，且它收录的是
 *    平台自己的文案，未必有这里的签语）。改签语后必须重新生成，否则屏上是方框。
 *    底部提示刻意只用 ASCII，这样不依赖中文字库。
 */

#include "ui_fortune.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "lvgl.h"
#include "sdgoods_board.h"    /* 平台层：屏 / 陀螺仪 / 框架 / 栅格常量 */
#include "sdgoods_gesture.h"  /* sdgoods_app_on_tap：点按兜底抽签（带位移守卫） */

LV_FONT_DECLARE(si_yuan_black_icon_14);
LV_FONT_DECLARE(fortune_cn_22);
LV_FONT_DECLARE(fortune_cn_26);

static const char *TAG = "ui_fortune";

/* ---- 配色：红签金框，签文面用象牙纸色 ---- */
#define COL_BACK_TOP   0x8E1B1B
#define COL_BACK_BOT   0x4E0B0B
#define COL_GOLD       0xD4AF37
#define COL_GOLD_SOFT  0xF3D98B
#define COL_PAPER_TOP  0xF9EDD0
#define COL_PAPER_BOT  0xE6CE9F
#define COL_INK        0x7A1A12
#define COL_INK_SOFT   0x9A3B2A

/* ---- 几何：全部落在圆屏安全矩形 240x240 内（圆心 180,180）---- */
#define CARD_W_IDLE    120
#define CARD_H_IDLE    200
#define CARD_W_FULL    224
#define CARD_H_FULL    224

/* ---- 摇动判据：累计摇满 2 秒出签 ----
 *
 * ⚠️ 阈值是「扣掉零偏之后的净动作量」，不是陀螺仪原始模长。
 * 板载 QMI8658 静止时三轴读数约 -10/21/-1，合成模长恒为 ~23 dps（真机实测）。
 * 早先直接拿原始模长比 38：静止就已经 23，手一抖就过线 —— 用户反馈「刚进去就
 * 显示正在摇动」「轻轻晃一下就出签」。现在开机先在安静窗口里逐轴量出零偏，
 * 之后用「三轴各自扣零偏再合成」的净角速度判定，静止时自然落在 0 附近。 */
#define SHAKE_MAG_ON       14.0f /* 净角速度 ≥14 dps 才算「正在摇」 */
#define SHAKE_MAG_OFF      7.0f  /* 净角速度 <7 dps 才算「停下」（回差 2:1） */
#define SHAKE_ON_CONFIRM   2     /* 连续几个采样都过线才算，滤掉单点尖峰 */
#define SHAKE_SETTLE_MS    600   /* 进应用后静默采样这么久，只用来量零偏 */
#define SHAKE_BIAS_ALPHA   0.03f /* 安静时的零偏跟踪速率（50Hz 下时间常数约 0.7s） */
#define SHAKE_BIAS_MAX     58.0f /* 单轴零偏合理上限（满量程 64 dps），出界就钳住 */
#define SHAKE_HOLD_MS      2000 /* 累计摇够 2 秒出签 */
#define SHAKE_GAP_MS       350  /* 停顿超过此值：进度清零重来 */
#define SHAKE_SWING_HZ     4.0f /* 摇动时的视觉摆动频率 */
#define SHAKE_AMP          15   /* 摇动时签条的左右摆幅（px） */
#define GYRO_SAMPLE_MS     20   /* 陀螺仪采样周期 */
#define REDRAW_GUARD_MS    600  /* 出签后冷却，防同一把晃动连续触发 */

typedef enum {
    ST_IDLE = 0,   /* 背面待机，可摇 */
    ST_REARM,      /* 上一签收回背面（缩小）中 */
    ST_FLIP,       /* 翻面展开中 */
    ST_DONE,       /* 已出签，等下一次摇动 */
} app_state_t;

typedef struct {
    int         no;       /* 固定签号 1..100（与签文绑定，不是随机数） */
    const char *level;    /* 上上签 / 上签 / 中签（26px） */
    const char *tag;      /* 英文注脚（14px，ASCII ⇒ 不依赖中文字库） */
    const char *verse1;   /* 签语上句（22px） */
    const char *verse2;   /* 签语下句（22px） */
} fortune_t;

/* 100 支签：上上签 25 / 上签 33 / 中签 42（比例与最初 12 条版本一致：25% / 33% / 42%）。
 * 每支签的 no 是**固定签号**，与签文绑定 —— 同一支签永远是同一个号码，
 * 像真签筒里的一支竹签；不要改成随机数（那样同一条签每次显示不同号，看着像出错）。
 *
 * 每行的每个汉字都会被烘进 main/fonts/fortune_cn_*.c，改完必须重新生成字体，
 * 否则屏上是方框。生成参数见 main/fonts/fortune_cn_22.c 文件头的 Opts 注释。 */
static const fortune_t k_fortunes[] = {
    {   1, "上上签", "GREAT FORTUNE", "万事顺遂", "心想事成" },
    {   2, "上上签", "GREAT FORTUNE", "柳暗花明", "渐入佳境" },
    {   3, "上上签", "GREAT FORTUNE", "春风得意", "花开并蒂" },
    {   4, "上上签", "GREAT FORTUNE", "鹏程万里", "青云直上" },
    {   5, "上上签", "GREAT FORTUNE", "金玉满堂", "富贵荣华" },
    {   6, "上上签", "GREAT FORTUNE", "福如东海", "寿比南山" },
    {   7, "上上签", "GREAT FORTUNE", "三阳开泰", "四季平安" },
    {   8, "上上签", "GREAT FORTUNE", "五谷丰登", "六合同春" },
    {   9, "上上签", "GREAT FORTUNE", "七星高照", "八面玲珑" },
    {  10, "上上签", "GREAT FORTUNE", "十全十美", "百事亨通" },
    {  11, "上上签", "GREAT FORTUNE", "千祥云集", "万象更新" },
    {  12, "上上签", "GREAT FORTUNE", "前程似锦", "步步高升" },
    {  13, "上上签", "GREAT FORTUNE", "喜从天降", "笑口常开" },
    {  14, "上上签", "GREAT FORTUNE", "枯木逢春", "寒梅傲雪" },
    {  15, "上上签", "GREAT FORTUNE", "时来运转", "否极泰来" },
    {  16, "上上签", "GREAT FORTUNE", "花开富贵", "竹报平安" },
    {  17, "上上签", "GREAT FORTUNE", "龙腾虎跃", "凤舞九天" },
    {  18, "上上签", "GREAT FORTUNE", "天赐良缘", "地献吉祥" },
    {  19, "上上签", "GREAT FORTUNE", "锦上添花", "雪中送炭" },
    {  20, "上上签", "GREAT FORTUNE", "一路顺风", "满载而归" },
    {  21, "上上签", "GREAT FORTUNE", "旭日东升", "霞光万丈" },
    {  22, "上上签", "GREAT FORTUNE", "松柏长青", "兰桂齐芳" },
    {  23, "上上签", "GREAT FORTUNE", "龙凤呈祥", "麒麟献瑞" },
    {  24, "上上签", "GREAT FORTUNE", "功成名就", "衣锦还乡" },
    {  25, "上上签", "GREAT FORTUNE", "国泰民安", "家和业兴" },
    {  26, "上签", "GOOD FORTUNE", "贵人相助", "水到渠成" },
    {  27, "上签", "GOOD FORTUNE", "静待时机", "厚积薄发" },
    {  28, "上签", "GOOD FORTUNE", "星光璀璨", "前路可期" },
    {  29, "上签", "GOOD FORTUNE", "守正出奇", "稳中求进" },
    {  30, "上签", "GOOD FORTUNE", "勤能补拙", "俭以养德" },
    {  31, "上签", "GOOD FORTUNE", "读书明理", "行善积福" },
    {  32, "上签", "GOOD FORTUNE", "厚德载物", "自强不息" },
    {  33, "上签", "GOOD FORTUNE", "海纳百川", "有容乃大" },
    {  34, "上签", "GOOD FORTUNE", "壁立千仞", "无欲则刚" },
    {  35, "上签", "GOOD FORTUNE", "知足常乐", "随遇而安" },
    {  36, "上签", "GOOD FORTUNE", "宁静致远", "淡泊明志" },
    {  37, "上签", "GOOD FORTUNE", "饮水思源", "叶落归根" },
    {  38, "上签", "GOOD FORTUNE", "春华秋实", "夏雨冬雪" },
    {  39, "上签", "GOOD FORTUNE", "山河无恙", "人间皆安" },
    {  40, "上签", "GOOD FORTUNE", "风调雨顺", "岁稔年丰" },
    {  41, "上签", "GOOD FORTUNE", "邻里和睦", "亲友相亲" },
    {  42, "上签", "GOOD FORTUNE", "良师益友", "切磋琢磨" },
    {  43, "上签", "GOOD FORTUNE", "勤耕不辍", "秋收可期" },
    {  44, "上签", "GOOD FORTUNE", "日积月累", "水滴石穿" },
    {  45, "上签", "GOOD FORTUNE", "绳锯木断", "铁杵成针" },
    {  46, "上签", "GOOD FORTUNE", "循序渐进", "水涨船高" },
    {  47, "上签", "GOOD FORTUNE", "脚踏实地", "步步为营" },
    {  48, "上签", "GOOD FORTUNE", "心平气和", "事缓则圆" },
    {  49, "上签", "GOOD FORTUNE", "欲速不达", "从容不迫" },
    {  50, "上签", "GOOD FORTUNE", "审时度势", "量力而行" },
    {  51, "上签", "GOOD FORTUNE", "见微知著", "防患未然" },
    {  52, "上签", "GOOD FORTUNE", "知己知彼", "百战不殆" },
    {  53, "上签", "GOOD FORTUNE", "居安思危", "有备无患" },
    {  54, "上签", "GOOD FORTUNE", "小成可喜", "大器晚成" },
    {  55, "上签", "GOOD FORTUNE", "守得云开", "见得月明" },
    {  56, "上签", "GOOD FORTUNE", "苦尽甘来", "雨后初晴" },
    {  57, "上签", "GOOD FORTUNE", "桃李成蹊", "松筠有节" },
    {  58, "上签", "GOOD FORTUNE", "温故知新", "敦行不怠" },
    {  59, "中签", "STEADY LUCK", "行稳致远", "安之若素" },
    {  60, "中签", "STEADY LUCK", "稍安勿躁", "转机将至" },
    {  61, "中签", "STEADY LUCK", "心之所向", "素履以往" },
    {  62, "中签", "STEADY LUCK", "云开见月", "静待花开" },
    {  63, "中签", "STEADY LUCK", "且行且惜", "静候佳音" },
    {  64, "中签", "STEADY LUCK", "山重水复", "峰回有径" },
    {  65, "中签", "STEADY LUCK", "欲扬先抑", "将进且退" },
    {  66, "中签", "STEADY LUCK", "蓄势待发", "静水流深" },
    {  67, "中签", "STEADY LUCK", "韬光养晦", "待时而动" },
    {  68, "中签", "STEADY LUCK", "不疾不徐", "亦步亦趋" },
    {  69, "中签", "STEADY LUCK", "进退有度", "取舍有方" },
    {  70, "中签", "STEADY LUCK", "得失随缘", "心安即是" },
    {  71, "中签", "STEADY LUCK", "未雨绸缪", "防微杜渐" },
    {  72, "中签", "STEADY LUCK", "谋事在人", "成事在天" },
    {  73, "中签", "STEADY LUCK", "尽心尽力", "听天由命" },
    {  74, "中签", "STEADY LUCK", "三思而行", "再思可矣" },
    {  75, "中签", "STEADY LUCK", "慎终如始", "则无败事" },
    {  76, "中签", "STEADY LUCK", "积跬步者", "至千里也" },
    {  77, "中签", "STEADY LUCK", "锲而不舍", "金石可镂" },
    {  78, "中签", "STEADY LUCK", "玉经雕琢", "方成其器" },
    {  79, "中签", "STEADY LUCK", "人经学问", "方明其理" },
    {  80, "中签", "STEADY LUCK", "临渊羡鱼", "不如结网" },
    {  81, "中签", "STEADY LUCK", "扬汤止沸", "不如去薪" },
    {  82, "中签", "STEADY LUCK", "塞翁失马", "焉知非福" },
    {  83, "中签", "STEADY LUCK", "失之东隅", "收之桑榆" },
    {  84, "中签", "STEADY LUCK", "尺有所短", "寸有所长" },
    {  85, "中签", "STEADY LUCK", "金无足赤", "人无完人" },
    {  86, "中签", "STEADY LUCK", "月有盈亏", "事有起落" },
    {  87, "中签", "STEADY LUCK", "花无百日", "人无千日" },
    {  88, "中签", "STEADY LUCK", "潮起潮落", "云卷云舒" },
    {  89, "中签", "STEADY LUCK", "风来疏竹", "风过无声" },
    {  90, "中签", "STEADY LUCK", "雁过寒潭", "雁去无影" },
    {  91, "中签", "STEADY LUCK", "静以修身", "学以广才" },
    {  92, "中签", "STEADY LUCK", "恬淡寡欲", "心静自安" },
    {  93, "中签", "STEADY LUCK", "不忮不求", "何用不臧" },
    {  94, "中签", "STEADY LUCK", "心宽体胖", "量大福大" },
    {  95, "中签", "STEADY LUCK", "少即是多", "慢即是快" },
    {  96, "中签", "STEADY LUCK", "留白之处", "自有天地" },
    {  97, "中签", "STEADY LUCK", "退一步者", "海阔天空" },
    {  98, "中签", "STEADY LUCK", "让三分者", "天宽地阔" },
    {  99, "中签", "STEADY LUCK", "忍一时者", "风平浪静" },
    { 100, "中签", "STEADY LUCK", "守拙抱朴", "与世无争" },
};
#define FORTUNE_N  ((int)(sizeof(k_fortunes) / sizeof(k_fortunes[0])))

static lv_obj_t *s_scr;
static lv_obj_t *s_card;        /* 签条本体（两层签面都挂在它下面） */
static lv_obj_t *s_face_back;
static lv_obj_t *s_face_front;
static lv_obj_t *s_lbl_tag;
static lv_obj_t *s_lbl_level;
static lv_obj_t *s_lbl_v1;
static lv_obj_t *s_lbl_v2;
static lv_obj_t *s_lbl_no;
static lv_obj_t *s_lbl_hint;
static sdgoods_tap_ctx_t s_tap_ctx;

static app_state_t s_state = ST_IDLE;
static int64_t s_last_sample_us;
static int64_t s_last_draw_us;
static int       s_draw_no;
static int       s_last_fortune = -1;

/* 摇动累计计时 */
static bool    s_shaking_now;   /* 当前这一采样是否「正在摇」 */
static int64_t s_hold_us;       /* 已累计的摇动时长 */
static int64_t s_last_on_us;    /* 最近一次「正在摇」的时刻（判断停顿） */
static float   s_bias_x;        /* 陀螺仪三轴静止零偏（dps）—— 开机静默窗口里逐轴量出来 */
static float   s_bias_y;
static float   s_bias_z;
static bool    s_settled;       /* 零偏是否已标定（静默窗口结束） */
static int64_t s_settle_us;     /* 静默窗口里的累计采样次数换算的时长 */
static int     s_on_count;      /* 连续过线采样数（滤单点尖峰） */
static bool    s_redraw_armed;  /* 出签后已经静止过：这时再摇才会收签重抽 */
static char    s_hint[24];      /* 当前底部提示，避免同文案重复重绘 */
static int64_t s_hint_us;       /* 上次刷新进度的时刻 */

/* ===========================================================================
 * 退出清理：外壳先切屏再回调这里，可以放心删资源
 * ========================================================================= */
/* ⚠️ 名字别叫 on_exit —— libc 里有同名函数，会报 conflicting types */
static void on_menu_exit(void)
{
    s_scr = NULL;
    s_card = s_face_back = s_face_front = NULL;
    s_lbl_tag = s_lbl_level = s_lbl_v1 = s_lbl_v2 = s_lbl_no = s_lbl_hint = NULL;
    s_state = ST_IDLE;
    s_hold_us = 0;
    s_shaking_now = false;
    s_last_on_us = 0;
    s_bias_x = s_bias_y = s_bias_z = 0.0f;
    s_settled = false;
    s_settle_us = 0;
    s_on_count = 0;
    s_redraw_armed = false;
    s_hint[0] = '\0';
    ESP_LOGI(TAG, "exit");
}

/* ===========================================================================
 * 小工具
 * ========================================================================= */
static lv_obj_t *make_label(lv_obj_t *parent, const lv_font_t *font, lv_color_t color,
                            const char *text, lv_coord_t y)
{
    lv_obj_t *lbl = lv_label_create(parent);
    lv_label_set_text(lbl, text);
    lv_obj_set_style_text_font(lbl, font, 0);
    lv_obj_set_style_text_color(lbl, color, 0);
    lv_obj_align(lbl, LV_ALIGN_TOP_MID, 0, y);
    return lbl;
}

/* 设置签条尺寸并居中。
 * ⚠️ 只用 align(CENTER) 定位，摇摆用 translate_x 叠加：
 *    不要去读 lv_obj_get_x/get_y 当基准点 —— align 之后坐标要等下一次布局刷新才更新，
 *    读到的是旧值，缓存下来会让签条在下次摇动时偏到屏幕外侧。
 *    translate 是样式偏移，与布局无关，取 0 即回正。 */
static void apply_card_size(lv_coord_t w, lv_coord_t h)
{
    if (!s_card) {
        return;
    }
    lv_obj_set_size(s_card, w, h);
    lv_obj_align(s_card, LV_ALIGN_CENTER, 0, 0);
    /* 摇摆用的 translate_x 是独立样式，align 不会清它。
     * 这里一并归零 —— 否则出签时会把摇动残留的横向偏移带进翻面，
     * 呈现出来就是「签没在屏幕正中」（实测踩过）。 */
    lv_obj_set_style_translate_x(s_card, 0, 0);
}

static void reset_card_offset(void)
{
    if (s_card) {
        lv_obj_set_style_translate_x(s_card, 0, 0);
    }
}

/* 统一更新底部提示：内容没变就不碰标签，避免无谓重绘 */
static void set_hint(const char *text)
{
    if (!s_lbl_hint || !text) {
        return;
    }
    if (strcmp(s_hint, text) == 0) {
        return;
    }
    snprintf(s_hint, sizeof(s_hint), "%s", text);
    lv_label_set_text(s_lbl_hint, s_hint);
}

static void show_back_face(void)
{
    if (s_face_front) {
        lv_obj_add_flag(s_face_front, LV_OBJ_FLAG_HIDDEN);
    }
    if (s_face_back) {
        lv_obj_clear_flag(s_face_back, LV_OBJ_FLAG_HIDDEN);
    }
    apply_card_size(CARD_W_IDLE, CARD_H_IDLE);
    set_hint("SHAKE TO DRAW");
}

/* ===========================================================================
 * 动画
 * LVGL 8.3 的对象不支持旋转 / 缩放，「翻面」用「宽度收窄到 6px 再展开」实现。
 * ========================================================================= */
/* 摇动时的视觉反馈：按时间做正弦左右摆，由 poll 每拍驱动。
 * 不做成一次性动画 —— 摇多久由用户决定，摆动要跟着摇动持续。 */
static void update_wiggle(int64_t now_us)
{
    if (!s_card) {
        return;
    }
    const float t = (float)now_us / 1000000.0f;
    const int dx = (int)(SHAKE_AMP * sinf(t * 6.2831853f * SHAKE_SWING_HZ));
    lv_obj_set_style_translate_x(s_card, (lv_coord_t)dx, 0);   /* 只偏移，不改布局 */
}

static void anim_shrink(void *var, int32_t v)
{
    (void)var;
    const float t = (float)v / 1000.0f;
    apply_card_size((lv_coord_t)(CARD_W_IDLE + (6 - CARD_W_IDLE) * t),
                    (lv_coord_t)(CARD_H_IDLE + (CARD_H_FULL - CARD_H_IDLE) * t));
}

static void anim_grow(void *var, int32_t v)
{
    (void)var;
    const float t = (float)v / 1000.0f;
    apply_card_size((lv_coord_t)(6 + (CARD_W_FULL - 6) * t), CARD_H_FULL);
}

static void anim_rearm(void *var, int32_t v)
{
    (void)var;
    const float t = (float)v / 1000.0f;
    apply_card_size((lv_coord_t)(CARD_W_FULL + (CARD_W_IDLE - CARD_W_FULL) * t), CARD_H_IDLE);
}

static void anim_fade(void *var, int32_t v)
{
    (void)var;
    if (s_face_front) {
        lv_obj_set_style_opa(s_face_front, (lv_opa_t)v, 0);
    }
}

static void on_grow_ready(lv_anim_t *a)
{
    (void)a;
    s_state = ST_DONE;
    s_redraw_armed = false;   /* 必须等用户停手，见 poll_shake 里的说明 */
    s_hold_us = 0;
    s_shaking_now = false;
    s_last_on_us = 0;
    s_last_draw_us = esp_timer_get_time();
    set_hint("SHAKE AGAIN");

    lv_anim_t fa;
    lv_anim_init(&fa);
    lv_anim_set_var(&fa, s_face_front);
    lv_anim_set_exec_cb(&fa, anim_fade);
    lv_anim_set_values(&fa, 0, 255);
    lv_anim_set_time(&fa, 260);
    lv_anim_set_path_cb(&fa, lv_anim_path_ease_out);
    lv_anim_start(&fa);
}

static void render_fortune(void)
{
    /* 随机取一条，且不与上一次相同（连着抽到同一签像卡住了） */
    int idx = s_last_fortune;
    if (FORTUNE_N > 1) {
        while (idx == s_last_fortune) {
            idx = (int)(esp_random() % (uint32_t)FORTUNE_N);
        }
    } else {
        idx = 0;
    }
    s_last_fortune = idx;

    const fortune_t *f = &k_fortunes[idx];
    char no[16];
    snprintf(no, sizeof(no), "No.%02d", f->no);   /* 签号与签文绑定，不另行随机 */

    lv_label_set_text(s_lbl_tag, f->tag);
    lv_label_set_text(s_lbl_level, f->level);
    lv_label_set_text(s_lbl_v1, f->verse1);
    lv_label_set_text(s_lbl_v2, f->verse2);
    lv_label_set_text(s_lbl_no, no);
    s_draw_no++;
    ESP_LOGI(TAG, "draw #%d: No.%02d %s %s %s", s_draw_no, f->no, f->level, f->verse1, f->verse2);
}

static void on_shrink_ready(lv_anim_t *a)
{
    (void)a;
    /* 收到最窄的一刻换面：背面藏起来、签文面显示，随后展开 */
    if (s_face_back) {
        lv_obj_add_flag(s_face_back, LV_OBJ_FLAG_HIDDEN);
    }
    if (s_face_front) {
        lv_obj_clear_flag(s_face_front, LV_OBJ_FLAG_HIDDEN);
    }
    render_fortune();
    /* 出签铃音与「签文出现」对齐（不是摇够 2 秒那一刻）：
     * 平台自带 sfx 只在 BGM 运行时混音，本应用无 BGM，故走一次性通道。 */
    (void)sdgoods_audio_sfx_chime();

    lv_anim_t ga;
    lv_anim_init(&ga);
    lv_anim_set_var(&ga, s_card);
    lv_anim_set_exec_cb(&ga, anim_grow);
    lv_anim_set_values(&ga, 0, 1000);
    lv_anim_set_time(&ga, 340);
    lv_anim_set_path_cb(&ga, lv_anim_path_ease_out);
    lv_anim_set_ready_cb(&ga, on_grow_ready);
    lv_anim_start(&ga);
}

static void start_flip(void)
{
    s_state = ST_FLIP;
    if (s_face_front) {
        lv_obj_set_style_opa(s_face_front, LV_OPA_TRANSP, 0);
    }

    lv_anim_t sa;
    lv_anim_init(&sa);
    lv_anim_set_var(&sa, s_card);
    lv_anim_set_exec_cb(&sa, anim_shrink);
    lv_anim_set_values(&sa, 0, 1000);
    lv_anim_set_time(&sa, 240);
    lv_anim_set_path_cb(&sa, lv_anim_path_ease_in);
    lv_anim_set_ready_cb(&sa, on_shrink_ready);
    lv_anim_start(&sa);
}

static void on_rearm_ready(lv_anim_t *a)
{
    (void)a;
    reset_card_offset();
    show_back_face();
    s_state = ST_IDLE;
}

/* 把上一签收回待机尺寸（缩回签背），播完再交给下一次摇动 */
static void start_rearm(void)
{
    if (s_face_front) {
        lv_obj_add_flag(s_face_front, LV_OBJ_FLAG_HIDDEN);
    }
    if (s_face_back) {
        lv_obj_clear_flag(s_face_back, LV_OBJ_FLAG_HIDDEN);
    }
    set_hint("SHAKE TO DRAW");

    s_state = ST_REARM;
    lv_anim_t ra;
    lv_anim_init(&ra);
    lv_anim_set_var(&ra, s_card);
    lv_anim_set_exec_cb(&ra, anim_rearm);
    lv_anim_set_values(&ra, 0, 1000);
    lv_anim_set_time(&ra, 220);
    lv_anim_set_path_cb(&ra, lv_anim_path_ease_in_out);
    lv_anim_set_ready_cb(&ra, on_rearm_ready);
    lv_anim_start(&ra);
}

/* 开始抽签：摇够 2 秒或点按屏幕都会走到这里。
 *   · 待机 ⇒ 直接翻面出签；
 *   · 已出签 ⇒ 先把签收回背面，再由下一次摇动触发新的抽签。 */
static void start_draw(void)
{
    if (!s_scr) {
        return;
    }
    if (s_state == ST_REARM || s_state == ST_FLIP) {
        return;   /* 正在翻面 / 收签，忽略 */
    }

    const int64_t now = esp_timer_get_time();
    if (s_state == ST_DONE) {
        if (now - s_last_draw_us < (int64_t)REDRAW_GUARD_MS * 1000) {
            return;   /* 刚出签，先让它停一会儿 */
        }
        start_rearm();
        return;
    }

    show_back_face();
    start_flip();
}

/* ===========================================================================
 * 摇动检测：20ms 采样一次 QMI8658 陀螺仪（poll 里只读标志位，绝不阻塞）
 * ========================================================================= */
static void poll_shake(void)
{
    const int64_t now = esp_timer_get_time();
    if (now - s_last_sample_us < (int64_t)GYRO_SAMPLE_MS * 1000) {
        return;
    }
    const int64_t dt_us = now - s_last_sample_us;
    s_last_sample_us = now;

    int gx = 0, gy = 0, gz = 0;
    if (!sdgoods_hw_gyro(&gx, &gy, &gz)) {
        return;   /* IMU 不可用：仍可用点按抽签 */
    }

    /* ---- 零偏标定窗口 ----------------------------------------------------
     * 刚进应用的头 600ms 不判摇动，只量静止零偏。
     *
     * ⚠️ 必须**逐轴**标定，不能拿合成模长当零偏：真机静止读数约 x=-16 y=+32 z=-1，
     * 合成模长 36 dps —— 可它全是常量偏置，动起来时某一轴的增量几乎不会让模长变大
     * （实测摇动时 mag 仍在 35.8~36.7 之间跳），于是「扣模长」等于什么都没扣。
     * 逐轴相减后再合成，静止≈0、摇动才涨，这才是真正在测角速度。
     * 之后安静期继续慢速跟踪（温漂），动起来时冻结，避免把晃动当成零偏。 */
    if (!s_settled) {
        const float fx = (float)gx, fy = (float)gy, fz = (float)gz;
        const bool first = (s_settle_us == 0);
        s_bias_x = first ? fx : (s_bias_x * 0.8f + fx * 0.2f);
        s_bias_y = first ? fy : (s_bias_y * 0.8f + fy * 0.2f);
        s_bias_z = first ? fz : (s_bias_z * 0.8f + fz * 0.2f);
        s_settle_us += dt_us;
        if (s_settle_us >= (int64_t)SHAKE_SETTLE_MS * 1000) {
            s_settled = true;
            ESP_LOGI(TAG, "gyro bias calibrated: x=%.1f y=%.1f z=%.1f dps",
                     (double)s_bias_x, (double)s_bias_y, (double)s_bias_z);
        }
        return;
    }

    /* 净角速度：三轴各自扣掉零偏后再合成。静止时≈0，摇起来才涨。 */
    float dx = (float)gx - s_bias_x;
    float dy = (float)gy - s_bias_y;
    float dz = (float)gz - s_bias_z;
    const float act = sqrtf(dx * dx + dy * dy + dz * dz);

    /* 回差 + 连续确认：过 ON 要连续 SAMPLES 个采样点，掉到 OFF 以下立刻算停。
     * 单点尖峰（磕到桌子、磁吸吸上去的那一下）再来一次也凑不满 2 秒。 */
    /* 连续确认只在「从真正静止开始」时要：一次摇晃里 act 每个周期都会过零，
     * 若每次都重新确认，2 秒的累计会白损失一半（用户会感觉又变难摇了）。
     * 判据：GAP 窗口内刚有过动作 ⇒ 还在同一次摇晃里，直接进入。 */
    const bool recent = (s_last_on_us != 0) && ((now - s_last_on_us) / 1000 <= SHAKE_GAP_MS);
    if (!s_shaking_now) {
        if (act >= SHAKE_MAG_ON) {
            if (++s_on_count >= SHAKE_ON_CONFIRM || recent) {
                s_shaking_now = true;
                s_on_count = 0;
            }
        } else {
            s_on_count = 0;
        }
    } else if (act < SHAKE_MAG_OFF) {
        s_shaking_now = false;
    }

    /* 安静时慢慢跟一下零偏；正在摇时冻结（否则晃动会被当成新零偏吃掉） */
    if (!s_shaking_now) {
        s_bias_x += ((float)gx - s_bias_x) * SHAKE_BIAS_ALPHA;
        s_bias_y += ((float)gy - s_bias_y) * SHAKE_BIAS_ALPHA;
        s_bias_z += ((float)gz - s_bias_z) * SHAKE_BIAS_ALPHA;
        if (s_bias_x >  SHAKE_BIAS_MAX) s_bias_x =  SHAKE_BIAS_MAX;
        if (s_bias_x < -SHAKE_BIAS_MAX) s_bias_x = -SHAKE_BIAS_MAX;
        if (s_bias_y >  SHAKE_BIAS_MAX) s_bias_y =  SHAKE_BIAS_MAX;
        if (s_bias_y < -SHAKE_BIAS_MAX) s_bias_y = -SHAKE_BIAS_MAX;
        if (s_bias_z >  SHAKE_BIAS_MAX) s_bias_z =  SHAKE_BIAS_MAX;
        if (s_bias_z < -SHAKE_BIAS_MAX) s_bias_z = -SHAKE_BIAS_MAX;
    }

    /* 出签之后必须「先静止一会儿」才允许再摇 —— 否则出签那一下的余振、
     * 手放回磁吸的轻碰会被接着算进下一次累计，用户看到的就是「刚出的签
     * 一晃就没了、直接回到签背」。 */
    if (s_state == ST_DONE && !s_redraw_armed) {
        if (act < SHAKE_MAG_OFF && (now - s_last_draw_us) > (int64_t)REDRAW_GUARD_MS * 1000) {
            s_redraw_armed = true;
            ESP_LOGI(TAG, "quiet after draw: shake again to re-draw");
        }
        s_hold_us = 0;
        s_shaking_now = false;
        s_last_on_us = 0;
    } else if (s_shaking_now) {
        s_hold_us += dt_us;
        s_last_on_us = now;
    } else if (s_last_on_us && (now - s_last_on_us) / 1000 > SHAKE_GAP_MS) {
        s_hold_us = 0;          /* 停顿太久：进度清零，重新计时 */
    }

    /* 摇的过程中：签条跟着摆动、底部显示进度；停下后恢复待机提示。
     * 只在待机态给反馈 —— 已出签时摇动不该让签条抖动，
     * 否则「刚出的签被一晃就动」看起来像结果丢了。 */
    if (s_state == ST_IDLE) {
        if (s_hold_us > 0) {
            update_wiggle(now);
            /* 进度文案每 150ms 刷一次即可：lv_label_set_text 会触发重绘，
             * 每拍都设一次等于让整屏常驻刷新。 */
            if (now - s_hint_us >= 150000) {
                char hint[24];
                snprintf(hint, sizeof(hint), "SHAKING %d%%",
                         (int)(s_hold_us * 100 / ((int64_t)SHAKE_HOLD_MS * 1000)));
                set_hint(hint);
                s_hint_us = now;
            }
        } else {
            reset_card_offset();
            set_hint("SHAKE TO DRAW");
        }
    } else if (s_state == ST_DONE) {
        reset_card_offset();   /* 出签后位置固定，不随摇动偏移 */
    }

    if (s_hold_us >= (int64_t)SHAKE_HOLD_MS * 1000) {
        s_hold_us = 0;
        s_shaking_now = false;
        s_last_on_us = 0;
        if (s_state == ST_IDLE || s_state == ST_DONE) {
            ESP_LOGI(TAG, "shake reached %d ms (act %.0f)",
                     SHAKE_HOLD_MS, (double)act);
            start_draw();
        }
    }
}

/* ===========================================================================
 * 画面
 * ========================================================================= */
static lv_obj_t *make_face(lv_obj_t *parent)
{
    lv_obj_t *face = lv_obj_create(parent);
    lv_obj_set_size(face, LV_PCT(100), LV_PCT(100));
    lv_obj_set_pos(face, 0, 0);
    lv_obj_set_style_radius(face, 14, 0);
    lv_obj_set_style_pad_all(face, 0, 0);
    lv_obj_set_style_border_width(face, 2, 0);
    lv_obj_clear_flag(face, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(face, LV_OBJ_FLAG_CLICKABLE);
    return face;
}

static void build_back_face(lv_obj_t *parent)
{
    lv_obj_t *f = make_face(parent);
    lv_obj_set_style_bg_color(f, lv_color_hex(COL_BACK_TOP), 0);
    lv_obj_set_style_bg_grad_color(f, lv_color_hex(COL_BACK_BOT), 0);
    lv_obj_set_style_bg_grad_dir(f, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_border_color(f, lv_color_hex(COL_GOLD), 0);
    lv_obj_set_style_border_opa(f, LV_OPA_COVER, 0);

    /* 内嵌细金线：签纸的装帧感 */
    lv_obj_t *inner = lv_obj_create(f);
    lv_obj_set_size(inner, LV_PCT(86), LV_PCT(92));
    lv_obj_center(inner);
    lv_obj_set_style_radius(inner, 8, 0);
    lv_obj_set_style_bg_opa(inner, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_color(inner, lv_color_hex(COL_GOLD_SOFT), 0);
    lv_obj_set_style_border_width(inner, 1, 0);
    lv_obj_set_style_border_opa(inner, (lv_opa_t)140, 0);
    lv_obj_clear_flag(inner, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(inner, LV_OBJ_FLAG_CLICKABLE);

    /* 签面只留「签」字与装帧金线（不放品牌字样） */
    make_label(inner, &fortune_cn_26, lv_color_hex(COL_GOLD_SOFT), "签", 72);

    /* 签脚下的两条金线 */
    for (int i = 0; i < 2; i++) {
        lv_obj_t *ln = lv_obj_create(inner);
        lv_obj_set_size(ln, 44 - i * 16, 2);
        lv_obj_align(ln, LV_ALIGN_TOP_MID, 0, 118 + i * 8);
        lv_obj_set_style_bg_color(ln, lv_color_hex(COL_GOLD), 0);
        lv_obj_set_style_bg_opa(ln, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(ln, 0, 0);
        lv_obj_set_style_radius(ln, 1, 0);
        lv_obj_clear_flag(ln, LV_OBJ_FLAG_CLICKABLE);
    }
    s_face_back = f;
}

static void build_front_face(lv_obj_t *parent)
{
    lv_obj_t *f = make_face(parent);
    lv_obj_set_style_bg_color(f, lv_color_hex(COL_PAPER_TOP), 0);
    lv_obj_set_style_bg_grad_color(f, lv_color_hex(COL_PAPER_BOT), 0);
    lv_obj_set_style_bg_grad_dir(f, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_border_color(f, lv_color_hex(COL_GOLD), 0);
    lv_obj_set_style_border_width(f, 3, 0);
    lv_obj_set_style_border_opa(f, LV_OPA_COVER, 0);

    s_lbl_tag = make_label(f, &si_yuan_black_icon_14, lv_color_hex(COL_INK_SOFT), "", 16);
    lv_obj_set_style_text_letter_space(s_lbl_tag, 2, 0);
    s_lbl_level = make_label(f, &fortune_cn_26, lv_color_hex(COL_INK), "", 36);

    lv_obj_t *sep = lv_obj_create(f);
    lv_obj_set_size(sep, 128, 2);
    lv_obj_align(sep, LV_ALIGN_TOP_MID, 0, 82);
    lv_obj_set_style_bg_color(sep, lv_color_hex(0xB08A3E), 0);
    lv_obj_set_style_bg_opa(sep, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(sep, 0, 0);
    lv_obj_clear_flag(sep, LV_OBJ_FLAG_CLICKABLE);

    s_lbl_v1 = make_label(f, &fortune_cn_22, lv_color_hex(COL_INK), "", 100);
    s_lbl_v2 = make_label(f, &fortune_cn_22, lv_color_hex(COL_INK), "", 136);
    s_lbl_no = make_label(f, &fortune_cn_22, lv_color_hex(COL_INK_SOFT), "", 178);
    lv_obj_set_style_text_letter_space(s_lbl_no, 1, 0);

    lv_obj_add_flag(f, LV_OBJ_FLAG_HIDDEN);
    s_face_front = f;
}

/* 点按兜底：点一下屏幕等同一次抽签（连点两下 = 收签 + 再抽） */
static void on_tap_draw(void *user_data)
{
    (void)user_data;
    ESP_LOGI(TAG, "tap -> draw");
    start_draw();
}

void ui_fortune_start(void)
{
    if (s_scr) {
        lv_scr_load(s_scr);   /* 已创建过：直接切回，不重建 */
        return;
    }

    s_scr = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(s_scr, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_scr, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_scr, 0, 0);
    lv_obj_clear_flag(s_scr, LV_OBJ_FLAG_SCROLLABLE);

    /* 底部提示（圆屏 y=296 处弦宽约 250px，"SHAKE TO DRAW" 约 124px）。
     * 刻意只用 ASCII：不依赖中文字库，任何语言下都不必重生成字体。 */
    s_lbl_hint = make_label(s_scr, &si_yuan_black_icon_14, lv_color_hex(0x9A9A9A),
                            "SHAKE TO DRAW", 296);
    lv_obj_set_style_text_letter_space(s_lbl_hint, 2, 0);

    /* 签条本体：两层签面叠在一起，翻面只改尺寸 */
    s_card = lv_obj_create(s_scr);
    lv_obj_set_style_pad_all(s_card, 0, 0);
    lv_obj_set_style_border_width(s_card, 0, 0);
    lv_obj_set_style_radius(s_card, 14, 0);
    lv_obj_set_style_bg_opa(s_card, LV_OPA_TRANSP, 0);
    lv_obj_set_style_shadow_width(s_card, 20, 0);
    lv_obj_set_style_shadow_color(s_card, lv_color_hex(COL_GOLD), 0);
    lv_obj_set_style_shadow_opa(s_card, (lv_opa_t)50, 0);
    lv_obj_clear_flag(s_card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(s_card, LV_OBJ_FLAG_CLICKABLE);

    build_back_face(s_card);
    build_front_face(s_card);
    apply_card_size(CARD_W_IDLE, CARD_H_IDLE);

    sdgoods_app_on_tap(s_scr, &s_tap_ctx, on_tap_draw, NULL);

    lv_scr_load(s_scr);

    /* ★★★ 接入标准应用框架（三行，顺序别改）★★★
       bind 必须在 lv_scr_load 之后 —— 它要往当前屏上挂手势捕获层。 */
    sdgoods_app_shell_bind(s_scr);                 /* 顶部下滑出控制中心 */
    sdgoods_app_shell_set_exit_cb(on_menu_exit);   /* 退出时清理（切屏后才回调） */

    s_last_sample_us = esp_timer_get_time();
    s_last_draw_us = 0;
    s_shaking_now = false;
    s_hold_us = 0;
    s_last_on_us = 0;
    /* 零偏每次进应用重新量：设备可能换了摆放（磁吸/桌面/手持），旧值不再适用 */
    s_bias_x = s_bias_y = s_bias_z = 0.0f;
    s_settled = false;
    s_settle_us = 0;
    s_on_count = 0;
    s_redraw_armed = false;
    s_state = ST_IDLE;
    s_hint[0] = '\0';
    set_hint("SHAKE TO DRAW");
    ESP_LOGI(TAG, "start (%d fortunes, hold %d ms)", FORTUNE_N, SHAKE_HOLD_MS);
}

/* 每帧推进（平台主循环约 2ms 一轮）：不在前台立刻返回，只做 20ms 一次的采样 */
void ui_fortune_poll(void)
{
    if (!s_scr) {
        return;
    }
    poll_shake();
}

bool ui_fortune_is_open(void)
{
    /* 判「当前活动屏是不是我」而不是「对象还在」：退出后对象可能还没删干净，
     * 只判非空会让电源键短按被本应用反复吃掉（症状：「返回要点很多次」）。 */
    return s_scr != NULL && lv_scr_act() == s_scr;
}

/* 电源键短按「应用内一级返回」：已出签 → 把签收回待机（不退出应用）。
 * 返回 true 表示这次短按已被本应用消费，平台层不再执行默认导航
 * （多应用模式下默认导航 = 退出到启动器，那会让「按一下想收签」直接退出应用）。
 * 返回 false = 已在应用最外层（待机），交给平台决定（回启动器 / 熄屏）。 */
bool ui_fortune_back(void)
{
    if (!ui_fortune_is_open()) {
        return false;
    }
    if (s_state == ST_DONE) {
        ESP_LOGI(TAG, "power short: fortune -> back to idle");
        start_rearm();      /* 出签态 → 收签回待机，带缩回动画 */
        return true;
    }
    if (s_state == ST_IDLE) {
        return false;       /* 已在最外层 */
    }
    /* 翻面 / 收签动画进行中：吃掉这次短按，避免动画半路被重启打断 */
    return true;
}

/* 退出应用。
 * ⚠️ 单应用固件里「主页」就是本应用自己（apps_registry 的 home_show/apps_show 都指向
 *    ui_fortune_start），所以 sdgoods_app_shell_leave(true) 只会「回到同一屏」——
 *    退出瞬间 s_scr 又被 on_menu_exit 删掉，屏上什么都没变（用户看到的「长按没反应」）。
 *    被启动器装进 ota 槽运行时（MULTI），正确的退出是回启动器：那条路会写 otadata
 *    并重启，成功时不返回。 */
void ui_fortune_close(void)
{
    if (!s_scr) {
        return;
    }
    if (sdgoods_device_is_multi_app_mode()) {
        if (sdgoods_multi_app_exit_to_launcher()) {
            return;         /* 已重启回启动器（正常不返回） */
        }
    }
    sdgoods_app_shell_leave(true);   /* 单应用/宿主模式：回到本应用（语义上无上级） */
}
