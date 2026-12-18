// 墨水屏阅读器外壳 v0.3（配主板 v0.2：67×47.5，排线穿槽折到背面；拓竹 A1 mini，PLA/PETG）
// 用法：openscad -D 'part="front"' -o front.stl ereader-case-v0.2.scad
// part: front | back | keys | plate | assembly | check
//
// 坐标（装配状态，单位 mm）：
//   x 0..W  从正面看左 → 右
//   y 0..H  底边（USB-C）→ 顶边
//   z 0..T  后盖外表面 → 正面（屏幕）
// 主板原点（板左下角）在 (BX, BY)，主板正面（朝屏幕）在 z = PCB_F。

$fn = 48;
part = "assembly";
// 下巴样式：plain 原样 | text 压印文字 | bigkeys 大键帽 | grille 横纹
CHIN = "v2";
CHIN_TEXT = "ereader";

// ---------- 整机 ----------
W = 71;  H = 108;  T = 10;
R = 6;            // 平面圆角
WALL = 1.5;       // 左右上侧壁
WALL_B = 1.2;     // 底壁（主板离底边只有 1.5）
SKIN = 1.5;       // 正面面板厚
BACK = 1.2;       // 后盖厚
EDGE = 0.8;       // 正面外沿倒角
EDGE_B = 0.6;     // 背面外沿倒角
FIT = 0.2;        // 后盖与侧壁间隙

// ---------- 主板 ----------
BX = 2;  BY = 1.5;
PCB_W = 67;  PCB_H = 47.5;  PCB_T = 1.0;
PCB_F = T - SKIN - 2.5;          // 主板正面 z = 6.0（下巴叠层：面板 1.5 + 按键 2.5）
PCB_B = PCB_F - PCB_T;           // 主板背面 z = 5.0
BACK_COMP = 3.5;                 // 背面元件最高
MH = [[2.4, 9.2], [64.8, 9.0], [23.6, 2.4]];   // 安装孔（板坐标）
// v0.2.1：主板只有上面 3 个安装孔，都在下沿 11mm 以内，上半块板原来悬着。
// 加 4 根顶柱（后盖上，顶住主板背面没元件的地方，位置按 v0.2 坐标文件和背面图避开元件），
// 再加 4 块压块（前壳侧壁内侧，压住主板左右边上屏幕盖不到的 1.6mm 窄条）。板上没孔，所以不用螺丝也不用销。
SUP = [[1.9, 22, 3.0], [65.1, 19, 3.0], [33.5, 34, 3.0], [1.9, 46.0, 2.6]];  // 顶柱 [板 x, 板 y, 直径]
CLAMP = [[-1, 22], [1, 19], [-1, 45.6], [1, 45]];   // 压块 [左 -1 / 右 1, 板 y 中心]
CLAMP_L = 3.4;  CLAMP_IN = 2.1;                     // 压块沿边长度、从侧壁往里伸多少（盖住板边 1.6）
function dev(p) = [BX + p[0], BY + p[1]];

// ---------- 屏幕 SE0398NZ07（拆机实测：本体 63 × 90 × 1，排线根部再多 1） ----------
SCR_W = 63;  SCR_H = 90;  SCR_T = 1.0;
SCR_X = (W - SCR_W) / 2;  SCR_Y = BY + 11;  // 屏幕下沿 = 板 y 11（机身 12.5）
SLOT = [[22.4, 9.1], [44.4, 10.3]];         // 主板排线槽（板坐标，两端圆头）
P1_C = [33.5, 17.9];                      // 背面排线焊盘中心（板坐标；2026-12-14 主板 P1 上移 3mm，原 14.9）
FPC_W = 19;  FPC_L = 11;                   // 排线从底边中部伸出，末端 24P 金手指
AA_W = 59.0;  AA_H = 82.1;                 // 552×768 @ 0.1069mm 推算
AA_L = 2.0;   AA_TOP = 2.1;                // 照片实测（±0.3）：左右边框各 ~2.2，无排线一边 ~2.2，排线一边 ~6.2
AA_R = 5.0;   SCR_R = 2.0;                // 可视区圆角 R≈5、玻璃外角 R≈2（照片实测）
WIN_M = 0.5;                               // 视窗比可视区每边大
WIN_BOT_CUT = 1.0;   // v0.3b：实物装上后视窗底边（按键一侧）露出屏幕排线那边的边框，底边往上收 1mm
WIN_R_ADD = 1.5;     // v0.3b：视窗圆角 R5.5 → R7，盖住可视区四角外面的部分
SCR_GAP = 0.2;                             // 屏幕定位筋间隙
SCR_EXTRA_L = 0.5;                         // v0.2.1d：实物装屏幕长度方向短 0.5，定位框顶边往上让 0.5（底边/排线一侧不动）
SCR_BK = T - SKIN - SCR_T;                 // 屏幕背面 z = 7.5

// ---------- 正面三键（TS-1187A 5.1×5.1×1.5） ----------
KEY_Y = BY + 4.5;
KEY_X = [BX + 12.25, BX + 33.5, BX + 54.75];
KEY_PILL = [8.0, 4.2];      // 上页 / 下页 胶囊键
KEY_OK_D = 6.0;             // 确定键圆键
KEY_CLR = 0.25;             // 键帽与孔每边间隙
KEY_FLANGE = 1.0;           // 法兰比键帽每边大
KEY_UP = 1.5;               // 键帽凸出正面（v0.2.1：0.4 打出来和面板平齐，加到 1.5）
SW_H = 1.5;                 // 轻触开关总高
SW_TOP = PCB_F + SW_H;      // 开关顶 z = 7.5
FLANGE_T = (T - SKIN) - SW_TOP - 0.4;   // 法兰厚 0.6，下面留 0.4 的压柱

// ---------- 右侧电源键（同款 TS-1187A，直接焊线，卡在打印的座里） ----------
PWR_Y = H - 15;             // 离顶边 15
PWR_Z = 4.1;
PWR_SLOT = [9.0, 3.0];      // 侧壁开孔（y × z）
PWR_FL = 0.8;               // 法兰厚
PWR_NUB = 0.4;
PWR_NUB_D = 3.0;            // 压柱直径（加粗，开关位置有点偏也能压到）
PWR_OUT = 1.5;              // 电源键凸出侧壁（v0.2.1：0.5 → 1.5）
SWB = 5.1;                  // 开关本体边长
PWR_SW_TOP = W - WALL - PWR_FL - PWR_NUB;   // 开关按钮顶 x
PWR_SW_BACK = PWR_SW_TOP - SW_H;            // 开关焊盘面 x

// ---------- 接口 ----------
// v0.2.1f：实物主板上 USB-C 比模型更靠后盖，开口整体往后盖方向挪 1mm（USB_DZ）。开口下沿落到接缝以下，
// 前壳开口下面那条横边没有了，后盖边上开同样的半圆缺口，和前壳拼成完整的开口。
USB_DZ = 0.4;   // v0.3c：v0.3 实测开口低了约 0.6，1.0 → 0.4，下沿和下壳底板齐平
USB_X = BX + 33.5;  USB_W = 9.4;  USB_H = 3.6;  USB_Z = PCB_B - 1.6 - USB_DZ;
// v0.2.1：TF-01A 卡座 36.5 是座子中心，卡片本身偏向板 y 小的一侧（8 个触点中心约 34.5，
// 座子丝印 28.8..43.5，推弹机构在 y 大的一侧），卡片约在板 y 29.3..40.6。
// 开口改成对着卡片：中心板 y 35.0、宽 13.6；上沿一直开到主板背面，卡片离主板很近。
TF_Y = BY + 35.0;   TF_W = 13.6;  TF_Z0 = PCB_B - 2.4;  TF_Z1 = PCB_B;
// USB-C（SHOU HAN TYPE-C 16P QTWT）外壳前沿伸出板边 0.7（主板 v0.2 把座子往外挪了 0.66），
// 在装配里前沿 y≈0.8，底壁内面在 y 1.2：底壁内侧挖一个让位槽，深 0.6，USB_POCKET 是槽的宽和顶。
USB_FRONT = BY - 0.7;  USB_POCKET = [10.0, SPLIT + 1];   // v0.3：让位槽一直开到下壳上沿，主板从上面放进下壳时 USB-C 外壳能滑下去
// v0.2.1：后盖不开任何孔（充电灯、RESET、BOOT 都不开，需要时拆后盖按）

// ---------- 电池 60×40×4 ----------
BAT = [60, 40, 4];
BAT_X = 3.5;  BAT_Y = BY + PCB_H + 3;     // 主板上方 3mm，靠左

// ---------- 螺丝 ----------
M16_PILOT = 1.3;   M16_CLR = 1.8;   M16_CSK = 3.2;   // M1.6 沉头自攻
M2_PILOT = 1.6;    M2_CLR = 2.3;    M2_CSK = 4.0;    // M2 沉头自攻
TOP_SCREW = [];   // v0.2 卡扣版不用螺丝

// ---------- 卡扣 ----------
// 后盖上的悬臂卡扣：贴着侧壁内侧往上伸，头上的凸点卡进侧壁内侧的凹槽
SNAP_T = 1.0;  SNAP_W = 6;  SNAP_Z1 = SCR_BK - 0.3;   // 臂厚、宽、顶端高度（7.2）
BUMP = 0.6;    BUMP_Z = [5.6, 5.95, 6.25, 7.1];        // 凸点：底部 60° 斜面（卡住，用力可撬开），顶部 45° 导入
// [壁内表面上的点 x, y, 法向 nx, ny]
SNAPS = [[WALL, 60, -1, 0], [WALL, 88, -1, 0], [W - WALL, 60, 1, 0], [W - WALL, 78, 1, 0],
         [22, H - WALL, 0, 1], [W - 22, H - WALL, 0, 1]];
// v0.2.1：底边不再用唇边 + 后盖下沿台阶（打印悬空、拉丝），顶边也不再开撬口台阶。
// 底边改成两颗 M1.6×8 沉头自攻：从后盖穿过压柱、主板 MH1/MH2，拧进前壳安装柱。
BOT_SCREW = [0, 1, 2];  // 用螺丝的安装孔（MH 序号），其余的仍用定位销（v0.2.1e：MH3 也改螺丝，三颗 M1.6×8）
// v0.2.1e：实物装配后盖上的柱子先顶到主板，差 1mm 盖不上（硬压会把正面按键压死）。
// 后盖上顶主板的柱子（3 根压柱 + 4 根顶柱）都缩短 1mm，其它不动。
POST_TRIM = 1.0;
PIN_D = 1.4;       // v0.2.1d：定位销改在后盖压柱上，往上穿过主板 1.7 孔，插进前壳安装柱（先把主板套在后盖上，好装）
PIN_TOP = PCB_F + 1.4;   // 销顶 z 7.4
PIN_HOLE = 1.9;
SEAM = 0.4;        // 前壳背面外沿倒角，和后盖之间留一道小 V 缝，指甲能撬开卡扣

// ======================================================================
module rrect(w, h, r) { offset(r) offset(-r) square([w, h]); }
module outline(inset = 0) {
  translate([inset, inset]) rrect(W - 2 * inset, H - 2 * inset, max(R - inset, 0.5));
}
module cavity2d(extra = 0) {
  translate([WALL - extra, WALL_B - extra])
    rrect(W - 2 * WALL + 2 * extra, H - WALL - WALL_B + 2 * extra, R - WALL + extra);
}
module stadium(l, d) { hull() for (s = [-1, 1]) translate([s * (l - d) / 2, 0]) circle(d = d); }
module pcb2d() {
  difference() {
    translate([BX, BY]) hull() {
      for (x = [4.5, PCB_W - 4.5]) translate([x, 4.5]) circle(4.5);
      for (x = [1, PCB_W - 1]) translate([x, PCB_H - 1]) circle(1);
    }
    slot2d();
  }
}
module slot2d() hull() { r = (SLOT[1][1] - SLOT[0][1]) / 2;
  for (x = [SLOT[0][0] + r, SLOT[1][0] - r]) translate(dev([x, SLOT[0][1] + r])) circle(r); }

// 外形：正面、背面倒角
module body(z0, z1) {
  hull() {
    translate([0, 0, max(z0, EDGE_B)]) linear_extrude(min(z1, T - EDGE) - max(z0, EDGE_B)) outline();
    if (z0 < EDGE_B) translate([0, 0, z0]) linear_extrude(0.01) outline(EDGE_B - z0);
    if (z1 > T - EDGE) translate([0, 0, z1 - 0.01]) linear_extrude(0.01) outline(EDGE - (T - z1));
  }
}

// ======================================================================
// 前壳
module front_shell_v021() {   // v0.2.1 的前壳（带四周侧壁），v0.3 拿它按 SPLIT 拆分
  difference() {
    union() {
      difference() {
        body(BACK, T);
        translate([0, 0, BACK - 1]) linear_extrude(T - SKIN - BACK + 1) cavity2d();
      }
      screen_ribs();
      // 主板安装柱（从面板到主板正面）
      for (p = MH) translate([each dev(p), PCB_F]) cylinder(d = 3.2, h = T - SKIN - PCB_F + 0.01);
      // 顶部两颗后盖螺丝柱
      for (p = TOP_SCREW) translate([each p, BACK]) cylinder(d = 4.2, h = T - SKIN - BACK + 0.01);
      // 定位销（用螺丝的孔不要销）
      // 主板压块：贴着侧壁，从面板一直到主板正面，压住板边
      for (c = CLAMP) translate([c[0] < 0 ? WALL - 0.01 : W - WALL - CLAMP_IN, BY + c[1] - CLAMP_L / 2, PCB_F])
        cube([CLAMP_IN + 0.01, CLAMP_L, T - SKIN - PCB_F + 0.01]);
    }
    // 底边螺丝的底孔（M1.6 自攻，深到 z 8.3，离正面还有 1.7）
    for (i = BOT_SCREW) translate([each dev(MH[i]), PCB_F - 0.01]) cylinder(d = M16_PILOT, h = 8.3 - PCB_F);
    // 安装柱上的销孔（后盖的定位销插进来）
    for (i = [0 : len(MH) - 1]) if (len(search(i, BOT_SCREW)) == 0)
      translate([each dev(MH[i]), PCB_F - 0.01]) cylinder(d = PIN_HOLE, h = PIN_TOP + 0.2 - PCB_F + 0.01);
    // 卡扣凹槽（v0.3：扣臂在前盖上往下伸，凸点卡进下壳侧壁内侧）
    for (s = SNAPS) snap_at(s) translate([-0.01, -SNAP_W / 2 - 0.3, FBUMP_Z[0] - 0.15]) cube([BUMP + 0.1, SNAP_W + 0.6, FBUMP_Z[3] - FBUMP_Z[0] + 0.3]);
    // 视窗（正面向外 45° 倒角 0.6）
    translate([SCR_X + AA_L - WIN_M, SCR_Y + SCR_H - AA_TOP - AA_H - WIN_M + WIN_BOT_CUT, T - SKIN - 1])
      linear_extrude(SKIN + 2) rsq([AA_W + 2 * WIN_M, AA_H + 2 * WIN_M - WIN_BOT_CUT], AA_R + WIN_M + WIN_R_ADD);
    translate([SCR_X + AA_L - WIN_M, SCR_Y + SCR_H - AA_TOP - AA_H - WIN_M + WIN_BOT_CUT, T - 0.6])
      hull() {
        linear_extrude(0.01) rsq([AA_W + 2 * WIN_M, AA_H + 2 * WIN_M - WIN_BOT_CUT], AA_R + WIN_M + WIN_R_ADD);
        translate([-0.6, -0.6, 0.6]) linear_extrude(0.01) rsq([AA_W + 2 * WIN_M + 1.2, AA_H + 2 * WIN_M - WIN_BOT_CUT + 1.2], AA_R + WIN_M + WIN_R_ADD + 0.6);
      }
    chin_deco();
    // 键孔
    for (i = [0 : 2]) translate([KEY_X[i], KEY_Y, T - SKIN - 1]) linear_extrude(SKIN + 2) key2d(i, KEY_CLR);
    for (p = TOP_SCREW) translate([each p, BACK - 1]) cylinder(d = M2_PILOT, h = T - 0.6 - BACK + 1);
    // USB-C
    translate([USB_X, -1, USB_Z]) rotate([-90, 0, 0]) linear_extrude(WALL_B + 2) stadium(USB_W, USB_H);
    translate([USB_X, 0, USB_Z]) rotate([90, 0, 0]) hull() {   // 外口倒角 0.5
      translate([0, 0, -0.5]) linear_extrude(0.01) stadium(USB_W, USB_H);
      translate([0, 0, 0.01]) linear_extrude(0.01) stadium(USB_W + 1, USB_H + 1);
    }
    // USB-C 让位槽：底壁内侧，从背面边一直开到主板背面，留 0.6 壁厚
    translate([USB_X - USB_POCKET[0] / 2, 0.6, BACK - 1]) cube([USB_POCKET[0], WALL_B, USB_POCKET[1] - BACK + 1]);
    // TF 卡口（v0.2.1：去掉上下两边的指甲槽台阶，只留一个方口）
    translate([-1, TF_Y - TF_W / 2, TF_Z0]) cube([WALL + 2, TF_W, TF_Z1 - TF_Z0]);
    // 电源键孔
    translate([W - WALL - 1, PWR_Y, PWR_Z]) rotate([0, 90, 0]) linear_extrude(WALL + 2)
      rotate(90) stadium(PWR_SLOT[0] + 2 * KEY_CLR, PWR_SLOT[1] + 2 * KEY_CLR);
  }
}

// 屏幕定位筋：围住屏幕四边，底边中间给排线留口
module screen_ribs() {
  z0 = SCR_BK;  h = T - SKIN - z0 + 0.01;
  x0 = SCR_X - SCR_GAP;  y0 = SCR_Y - SCR_GAP;
  w = SCR_W + 2 * SCR_GAP;  hh = SCR_H + 2 * SCR_GAP + SCR_EXTRA_L;
  translate([0, 0, z0]) linear_extrude(h) difference() {
    translate([x0 - 0.8, y0 - 0.8]) square([w + 1.6, hh + 1.6]);
    translate([x0, y0]) square([w, hh]);
    translate([SCR_X + 10, y0 - 2]) square([SCR_W - 20, 3]);     // 排线口
    for (c = [[x0, y0], [x0 + w, y0], [x0, y0 + hh], [x0 + w, y0 + hh]])
      translate(c) square(3, center = true);                    // 角上让开，免得屏幕角卡住
  }
}

// 电源键座（v0.2.1 移到后盖上）：v0.2 的座做在前壳里，要从背面斜着塞开关，而且挡板悬空、
// x 方向零间隙，打出来装不进去。现在前壳只留侧壁上的键孔，开关压进后盖上的小托座：
// 背筋顶住开关背面，左右两片导向夹住开关前段，下面一条托底。键帽先从里面插进侧壁孔，
// 开关焊好线压进托座，盖后盖时开关正好停在键帽压柱后面（留 0.1 间隙）。
PWR_RIB = PWR_SW_BACK - 0.1;   // 背筋前面 x（开关背面贴着它）
PWR_RIB_T = 2.8;               // 背筋厚
module power_cradle() {
  // 注意：键帽法兰 y ±5.7，连壁块从 y 5.9 起
  zt = PWR_Z + SWB / 2 - 0.7;  // 背筋、导向片顶 z 5.95
  // v0.2.1b：TS-1187A 的 4 只脚在开关两侧（跨距 6.5、脚距 3.7，主板封装），焊锡和线头鼓在脚上。
  // 原来左右两片导向片从开关背面 0.4 处开始，正好挡着脚上的焊点：焊了线以后开关往下压，
  // 下面那只焊点会顶在导向片上，塞不进去。现在导向片从开关背面 0.8 以外开始，
  // 焊点（按鼓出 0.7 算）、线头和光脚都从导向片后面过去；托底也收窄，不碰下面那排脚。
  gb = PWR_RIB + 0.8;          // 导向片从这里开始
  g1 = PWR_SW_TOP - 0.1;       // 到开关按钮面为止，不碰键帽
  // 背筋（中间 4mm 宽，两边给焊线走）。v0.2.1：厚度 1.2 → 2.8（往电池那边加厚，贴到电池围边），
  // 1.2 厚的薄片用力按电源键时会弯，层间也容易断。前壳这里正好在屏幕边缘下面，挂不了支撑。
  translate([PWR_RIB - PWR_RIB_T, PWR_Y - 2, BACK - 0.01]) cube([PWR_RIB_T, 4, zt - BACK + 0.01]);
  // 左右导向片：间隙每边 0.05，夹住开关靠前的那一段
  // v0.2.1g：原来导向片只有 0.7 × 1.0、高 4.75，像两根细柱子，很容易断。
  // 现在只往外加厚到 2.3，根部外侧加 45° 斜撑；导向片后面（焊脚、焊点、焊线那一侧）和两侧外面全部空着，
  // 不加连到背筋的筋（v0.2.1g 初版加了，挡住焊线，开关放不进去）。夹开关的两个面位置不变。
  gy0 = SWB / 2 + 0.05;        // 夹面 y 2.6
  gw = 2.3;                    // 导向片厚（往外）
  PWR_FOOT_Y = 7.4;            // 连到侧壁的那块到 y ±7.4
  for (s = [-1, 1]) mirror([0, s < 0 ? 1 : 0, 0]) translate([0, PWR_Y * (s < 0 ? -1 : 1), 0]) {
    translate([gb, gy0, BACK - 0.01]) cube([g1 - gb, gw, zt - BACK + 0.01]);
    // v0.3a：导向片外侧再接一块"脚"，一直连到右侧壁（v0.3 侧壁和托座在同一个零件上）。
    // 只在键帽法兰外面（y > 5.9），不挡键帽从上面放下去；导向片后面（焊脚、焊线一侧）仍然空着。
    translate([gb, gy0 + gw - 0.01, BACK - 0.01]) cube([g1 - gb, PWR_FOOT_Y - gy0 - gw + 0.01, zt - BACK + 0.01]);
    translate([gb, 5.9, BACK - 0.01]) cube([W - WALL - gb + 0.01, PWR_FOOT_Y - 5.9, zt - BACK + 0.01]);
    hull() {   // 根部 45° 斜撑（朝外，只在导向片下面）
      translate([gb, gy0 + gw - 0.01, BACK - 0.01]) cube([g1 - gb, 0.01, 1.5]);
      translate([gb, gy0 + gw - 0.01, BACK - 0.01]) cube([g1 - gb, 1.5, 0.01]);
    }
  }
  // 托底：开关下沿落在 z 1.55，宽 4.4，不碰下面那排脚
  translate([PWR_RIB + 0.4, PWR_Y - 2.2, BACK - 0.01]) cube([g1 - PWR_RIB - 0.4, 4.4, PWR_Z - SWB / 2 - BACK + 0.01]);
}

// ======================================================================
// 后盖：平板 + 定位裙边 + 主板压柱 + 电池围边 + 屏幕支撑柱
module back_cover_v021() {
  standoff_h = PCB_B - BACK - POST_TRIM;   // 2.8（模型里柱顶离主板背面 1mm，实物正好贴上）
  difference() {
    union() {
      body(0, BACK);
      // 定位裙边
      translate([0, 0, BACK - 0.01]) linear_extrude(1.0) difference() {
        cavity2d(-FIT);
        cavity2d(-FIT - 0.8);
        square([W, BY + PCB_H + 1]);                                  // 主板区不要裙边（靠压柱定位）
        translate([W - 12, PWR_Y - 9]) square([12, 18]);              // 电源键座
        for (s = SNAPS) snap_at2(s) translate([-2.5, -SNAP_W / 2 - 0.6]) square([3.5, SNAP_W + 1.2]);   // 卡扣两边断开
      }
      power_cradle();
      // 主板压柱
      for (p = MH) translate([each dev(p), BACK - 0.01]) cylinder(d = 3.2, h = standoff_h + 0.01);
      // 定位销（用螺丝的孔不要销）：从压柱顶往上穿过主板，顶部 0.3 倒角好对孔
      for (i = [0 : len(MH) - 1]) if (len(search(i, BOT_SCREW)) == 0) translate([each dev(MH[i]), PCB_B - 0.01]) {
        cylinder(d = PIN_D, h = PIN_TOP - 0.3 - PCB_B + 0.01);
        translate([0, 0, PIN_TOP - 0.3 - PCB_B]) cylinder(d1 = PIN_D, d2 = PIN_D - 0.6, h = 0.3);
      }
      // 主板顶柱（上半块板）
      for (p = SUP) translate([each dev([p[0], p[1]]), BACK - 0.01]) cylinder(d = p[2], h = standoff_h + 0.01);
      // 电池围边（高 1.2）
      translate([0, 0, BACK - 0.01]) linear_extrude(1.2) difference() {
        translate([BAT_X - 1.0, BAT_Y - 1.0]) square([BAT[0] + 2.0, BAT[1] + 2.0]);
        translate([BAT_X - 0.2, BAT_Y - 0.2]) square([BAT[0] + 0.4, BAT[1] + 0.4]);
        translate([BAT_X + 12, BAT_Y - 2]) square([16, 3]);         // 电池线出口（朝 J11）
        translate([BAT_X + BAT[0] - 3, BAT_Y + 8]) square([4, 24]); // 右侧让电源键线经过
        for (s = SNAPS) snap_at2(s) translate([-3, -SNAP_W / 2 - 0.6]) square([4, SNAP_W + 1.2]);
      }
      // 屏幕上部支撑柱（电池上方），顶到屏幕背面下 0.2，贴泡棉胶
      for (x = [12, 30, 48]) translate([x, BAT_Y + BAT[1] + 5, BACK - 0.01])
        cylinder(d = 4, h = SCR_BK - 0.2 - BACK + 0.01);
    }
    // USB-C 开口在后盖边上的那一半（含外口倒角）
    translate([USB_X, -1, USB_Z]) rotate([-90, 0, 0]) linear_extrude(WALL_B + 1) stadium(USB_W, USB_H);
    translate([USB_X, 0, USB_Z]) rotate([90, 0, 0]) hull() {
      translate([0, 0, -0.5]) linear_extrude(0.01) stadium(USB_W, USB_H);
      translate([0, 0, 0.01]) linear_extrude(0.01) stadium(USB_W + 1, USB_H + 1);
    }
    // 压柱顶上的销孔 / 底边螺丝过孔 + 沉头
    for (i = [0 : len(MH) - 1])
      if (len(search(i, BOT_SCREW)) == 0) { }
      else translate(dev(MH[i])) csk(M16_CLR, M16_CSK, PCB_B);
  }
}
// 卡扣局部坐标：x 沿法向朝外（壁内表面在 x=0），y 沿壁，z 不变
module snap_at(s) translate([s[0], s[1], 0]) rotate(atan2(s[3], s[2])) children();
module snap_at2(s) translate([s[0], s[1]]) rotate(atan2(s[3], s[2])) children();
module snap_arm() {
  translate([-FIT - SNAP_T, -SNAP_W / 2, BACK - 0.01]) cube([SNAP_T, SNAP_W, SNAP_Z1 - BACK + 0.01]);
  translate([0, SNAP_W / 2 - 0.5, 0]) rotate([90, 0, 0]) linear_extrude(SNAP_W - 1)
    polygon([[-FIT - 0.01, BUMP_Z[0]], [-FIT + BUMP, BUMP_Z[1]], [-FIT + BUMP, BUMP_Z[2]], [-FIT - 0.01, BUMP_Z[3]]]);
}
module csk(d, dk, h) {
  translate([0, 0, -1]) cylinder(d = d, h = h + 2);
  translate([0, 0, -0.01]) cylinder(d1 = dk, d2 = d, h = (dk - d) / 2);
}

// ======================================================================
// 键帽：k = 0 上页，1 确定，2 下页，3 电源
module key2d(i, grow = 0) {
  if (CHIN == "v2") translate([0, -0.4]) {           // 键帽顶不超过机身 y 10（板 y 8.5），给排线折弯留位置
    if (i == 1) circle(d = 6.5 + 2 * grow);
    else offset(2.2 + grow) square([11 - 4.4, 6.5 - 4.4], center = true);
  }
  else if (CHIN == "bigkeys") translate([0, 2]) {          // 键帽往上加高，压柱仍在开关正中
    if (i == 1) circle(d = 11 + 2 * grow);
    else offset(2.5 + grow) square([14 - 5, 10 - 5], center = true);
  }
  else if (i == 1) circle(d = KEY_OK_D + 2 * grow);
  else stadium(KEY_PILL[0] + 2 * grow, KEY_PILL[1] + 2 * grow);
}
// 下巴装饰（正面向里压 0.5）
CHIN_Y0 = KEY_Y + 2.1;  CHIN_Y1 = SCR_Y + SCR_H - AA_TOP - AA_H - WIN_M + WIN_BOT_CUT;
module chin_deco() {
  d = 0.5;
  if (CHIN == "text")
    translate([W / 2, (CHIN_Y0 + CHIN_Y1) / 2, T - d]) linear_extrude(d + 1)
      text(CHIN_TEXT, size = 4.2, font = "DejaVu Sans:style=Bold", halign = "center", valign = "center", spacing = 1.1);
  if (CHIN == "grille")
    for (y = [CHIN_Y0 + 4 : 1.6 : CHIN_Y1 - 3.5]) translate([14, y, T - d]) linear_extrude(d + 1) hull() {
      circle(d = 0.7); translate([W - 28, 0]) circle(d = 0.7);
    }
  if (CHIN == "v2")
    translate([W / 2, (CHIN_Y1 + KEY_Y - 0.4 + 3.25 + 1) / 2, T - 0.3]) linear_extrude(1.3)
      text(CHIN_TEXT, size = 3, font = "DejaVu Sans:style=Bold", halign = "center", valign = "center", spacing = 1.1);
  if (CHIN == "bigkeys")
    translate([W / 2, (CHIN_Y1 + KEY_Y + 2 + 5.5) / 2, T - 0.3]) linear_extrude(1.3)
      text(CHIN_TEXT, size = 3, font = "DejaVu Sans:style=Bold", halign = "center", valign = "center", spacing = 1.1);
}
// 打印姿态：法兰贴床，键面朝上
module key_cap(i) {
  nub = (T - SKIN) - FLANGE_T - SW_TOP;   // 0.4
  translate([0, 0, 0]) cylinder(d = 2.2, h = nub + 0.01);
  translate([0, 0, nub]) linear_extrude(FLANGE_T) offset(KEY_FLANGE) key2d(i);
  translate([0, 0, nub + FLANGE_T - 0.01]) hull() {
    linear_extrude(SKIN + KEY_UP - 0.3) key2d(i);
    linear_extrude(SKIN + KEY_UP) offset(-0.3) key2d(i);
  }
}
module power_cap() {
  // 打印姿态：法兰贴床；装配时法兰在侧壁内侧，键面朝外（+x）
  // 压柱头倒角 0.3：盖后盖时键帽要是往里滑了一点，开关顶到斜面会把键帽推回去
  cylinder(d1 = PWR_NUB_D - 0.6, d2 = PWR_NUB_D, h = 0.3);
  translate([0, 0, 0.29]) cylinder(d = PWR_NUB_D, h = PWR_NUB - 0.29 + 0.01);
  translate([0, 0, PWR_NUB]) linear_extrude(PWR_FL) stadium(PWR_SLOT[0] + 2.4, PWR_SLOT[1] + 1.6);
  translate([0, 0, PWR_NUB + PWR_FL - 0.01]) hull() {
    linear_extrude(WALL + PWR_OUT - 0.3) stadium(PWR_SLOT[0], PWR_SLOT[1]);
    linear_extrude(WALL + PWR_OUT) stadium(PWR_SLOT[0] - 0.6, PWR_SLOT[1] - 0.6);
  }
}

// ======================================================================
// 打印姿态
module front_print() { translate([0, H, T]) rotate([180, 0, 0]) front_shell(); }   // 正面贴床
module back_print()  { back_cover(); }                                               // 外表面贴床
// 打印姿态：键面贴床（翻过来），法兰和压柱朝上，没有悬空
module keys_print() {
  for (i = [0 : 2]) translate([i * 18, 0, SKIN + KEY_UP + FLANGE_T + 0.4]) mirror([0, 0, 1]) key_cap(i);
  translate([52, 0, WALL + PWR_OUT + PWR_FL + PWR_NUB]) mirror([0, 0, 1]) rotate(90) power_cap();
}

// 装配状态下的键帽
module keys_assembled() {
  nub = (T - SKIN) - FLANGE_T - SW_TOP;
  for (i = [0 : 2]) translate([KEY_X[i], KEY_Y, SW_TOP]) key_cap(i);
  translate([PWR_SW_TOP, PWR_Y, PWR_Z]) rotate([0, 90, 0]) rotate(90) power_cap();
}

// ======================================================================
// 排线：屏幕下沿往后折 90°，穿主板槽，贴主板背面往上到 P1（包络按 19 宽算）
module fpc() {
  y0 = BY + SLOT[0][1];  x0 = W / 2 - FPC_W / 2;
  translate([x0, y0, PCB_F]) cube([FPC_W, SCR_Y - y0, SCR_BK + SCR_T - 0.3 - PCB_F]);   // 折弯区（屏幕下沿以下，主板正面到屏幕）
  translate([x0, y0, PCB_B - 0.4]) cube([FPC_W, 1.0, PCB_T + 0.4]);                     // 穿槽
  translate([x0, y0, PCB_B - 0.4]) cube([FPC_W, BY + P1_C[1] + 2.5 - y0, 0.4]);        // 背面贴到 P1
}
// 内部件简化模型（用于干涉检查和预览）
module internals() {
  color("darkgreen") translate([0, 0, PCB_B]) linear_extrude(PCB_T) difference() { pcb2d(); for (p = MH) translate(dev(p)) circle(d = 1.7); }
  // 背面元件包络（整板 3.5 高）
  color("gray") translate([0, 0, PCB_B - BACK_COMP]) linear_extrude(BACK_COMP) difference() {
    offset(-0.3) pcb2d();
    for (p = MH) translate(dev(p)) circle(d = 3.4);
    for (p = SUP) translate(dev([p[0], p[1]])) circle(d = p[2] + 0.2);
  }
  // 屏幕
  color("white") translate([SCR_X, SCR_Y, SCR_BK]) linear_extrude(SCR_T) rsq([SCR_W, SCR_H], SCR_R);
  // 排线（从屏幕底边垂到主板 P1，占 主板正面 ~ 屏幕背面 这一层）
  color("orange") fpc();
  // 正面开关
  color("black") for (x = KEY_X) translate([x - SWB / 2, KEY_Y - SWB / 2, PCB_F]) cube([SWB, SWB, SW_H]);
  // 电池
  color("steelblue") translate([BAT_X, BAT_Y, BACK + 0.1]) cube(BAT);
  // 电源键开关
  color("black") translate([PWR_RIB, PWR_Y - SWB / 2, PWR_Z - SWB / 2]) cube([SW_H, SWB, SWB]);
}

module assembly() {
  color("#3a3a38") front_shell();
  color("#55554f") back_cover();
  color("#d0a040") keys_assembled();
  internals();
}

// 干涉检查：任意两组之间的交集，应该为空
module check(a, b) {
  intersection() {
    if (a == "front") front_shell(); else if (a == "back") back_cover(); else keys_assembled();
    if (b == "int") internals(); else if (b == "back") back_cover(); else keys_assembled();
  }
}

if (part == "front") front_print();
else if (part == "back") back_print();
else if (part == "keys") keys_print();
else if (part == "plate") {           // A1 mini 180×180 一盘
  translate([-W - 4, -H / 2, 0]) front_print();
  translate([4, -H / 2, 0]) back_print();
  translate([W + 12, -20, 0]) rotate(90) keys_print();
}
else if (part == "assembly") assembly();
// 网页预览用的分件（装配坐标）
else if (part == "v_front") front_shell();
else if (part == "v_back") back_cover();
else if (part == "v_keys") keys_assembled();
else if (part == "v_pcb") translate([0, 0, PCB_B]) linear_extrude(PCB_T) difference() { pcb2d(); for (p = MH) translate(dev(p)) circle(d = 1.7); }
else if (part == "v_screen") translate([SCR_X, SCR_Y, SCR_BK]) linear_extrude(SCR_T) rsq([SCR_W, SCR_H], SCR_R);
else if (part == "v_aa") translate([SCR_X + AA_L, SCR_Y + SCR_H - AA_TOP - AA_H, SCR_BK + SCR_T]) linear_extrude(0.02) rsq([AA_W, AA_H], AA_R);
else if (part == "v_fpc") fpc();
else if (part == "v_bat") translate([BAT_X, BAT_Y, BACK + 0.1]) cube(BAT);
else if (part == "v_sw") {
  for (x = KEY_X) translate([x - SWB / 2, KEY_Y - SWB / 2, PCB_F]) cube([SWB, SWB, SW_H]);
  translate([PWR_RIB, PWR_Y - SWB / 2, PWR_Z - SWB / 2]) cube([SW_H, SWB, SWB]);
}
else if (part == "v_esp") translate([BX + 50.6 - 12.75, BY + 36.5 - 9, PCB_B - 3.1]) cube([25.5, 18, 3.1]);
else if (part == "v_parts") {
  translate([USB_X - 4.5, USB_FRONT, PCB_B - 3.2]) cube([9.0, 7.26, 3.2]);    // USB-C（前沿伸出板边 0.7）
  translate([BX, BY + 28.8, PCB_B - 1.85]) cube([14.6, 14.7, 1.85]);          // TF 卡座（丝印范围）
  translate([BX + 7 - 2, BY + 10.3 - 2, PCB_B - 1.8]) cube([4, 4, 1.8]);      // L1
}
else if (part == "closed") { color("#5a5a5e") front_shell(); color("#55554f") back_cover(); color("#d0a040") keys_assembled();
  color("white") translate([SCR_X, SCR_Y, SCR_BK]) linear_extrude(SCR_T) rsq([SCR_W, SCR_H], SCR_R); }
else if (part == "v03pwr") { color("#8fb3e0") intersection() { back_cover(); translate([50, PWR_Y - 14, -1]) cube([25, 28, T + 2]); }
  color("#d0a040") keys_assembled(); color("#222") translate([PWR_RIB, PWR_Y - SWB / 2, PWR_Z - SWB / 2]) cube([SW_H, SWB, SWB]); }
else if (part == "v03ex") { color("#8fb3e0") back_cover(); color("#5a5a5e") translate([0, 0, 14]) front_shell(); }
else if (part == "exploded") {
  color("#3a3a38") translate([0, 0, 30]) front_shell();
  color("#d0a040") translate([0, 0, 30]) keys_assembled();
  translate([0, 0, 12]) internals();
  color("#55554f") translate([0, 0, -12]) back_cover();
}
else if (part == "inside") { color("#3a3a38") front_shell(); color("#d0a040") keys_assembled(); }
else if (part == "section") intersection() { assembly(); translate([-1, KEY_Y - 50, -1]) cube([W + 2, 50 + 0.01, T + 2]); }
else if (part == "snapsec") intersection() { union() { color("#5a5a5e") front_shell(); color("#8fb3e0") back_cover(); } translate([-1, 55, -1]) cube([12, 10, T + 2]); }
else if (part == "lipsec") intersection() { union() { color("#5a5a5e") front_shell(); color("#8fb3e0") back_cover(); } translate([12, -1, -1]) cube([8, 10, T + 2]); }
else if (part == "xsec") intersection() { assembly(); translate([35.5, -1, -1]) cube([40, 32, T + 2]); }
else if (part == "c_front_int") check("front", "int");
else if (part == "c_back_int") check("back", "int");
else if (part == "c_keys_int") check("keys", "int");
else if (part == "c_front_back") check("front", "back");
else if (part == "c_front_keys") check("front", "keys");
else if (part == "c_back_keys") check("back", "keys");

// ======================================================================
// v0.3：四周侧壁从前壳挪到下壳。前盖 = 正面面板（屏幕框、键孔、安装柱、压块、卡扣臂），
// 下壳 = 托盘（底板 + 四周侧壁 + USB-C / TF / 电源键开口 + 电源开关托座 + 柱子）。
// 电源键孔改成从侧壁上沿往下开的 U 形槽：键帽、开关都从上面放进下壳，前盖上的小凸片把槽上半部分补上。
SPLIT = T - SKIN;            // 拆分面 z 8.5（面板背面）
FSNAP_Z0 = 2.6;              // 前盖扣臂下端 z
FBUMP_Z = [2.8, 3.35, 3.65, 4.0];   // 凸点：下面 45° 导入，上面 60° 卡住（用力可撬开）
LIP_T = 0.8;  LIP_H = 1.0;   // 前盖定位裙边（只在主板以上一段，下巴那里有键帽法兰）
LIP_Y0 = BY + PCB_H + 2;
PWR_U = [PWR_SLOT[0] + 2 * KEY_CLR, PWR_SLOT[1] + 2 * KEY_CLR];   // 电源键槽 9.5 × 3.5
module wall_zone(z0 = -1, z1 = SPLIT) translate([0, 0, z0]) linear_extrude(z1 - z0) difference() { offset(2) outline(); cavity2d(-0.02); }
module fsnap_arm() {
  translate([-FIT - SNAP_T, -SNAP_W / 2, FSNAP_Z0]) cube([SNAP_T, SNAP_W, SPLIT - FSNAP_Z0 + 0.01]);
  translate([0, SNAP_W / 2 - 0.5, 0]) rotate([90, 0, 0]) linear_extrude(SNAP_W - 1)
    polygon([[-FIT - 0.01, FBUMP_Z[0]], [-FIT + BUMP, FBUMP_Z[1]], [-FIT + BUMP, FBUMP_Z[2]], [-FIT - 0.01, FBUMP_Z[3]]]);
}
module pwr_slot2d(grow = 0) {   // 侧壁上的电源键孔（y-z 平面），往上一直开到 SPLIT
  hull() {
    translate([PWR_Y, PWR_Z]) stadium(PWR_U[0] + 2 * grow, PWR_U[1] + 2 * grow);
    translate([PWR_Y - PWR_U[0] / 2 - grow, SPLIT + 1]) square([PWR_U[0] + 2 * grow, 0.01]);
  }
}
module pwr_yz(x0, x1) translate([x0, 0, 0]) rotate([90, 0, 90]) linear_extrude(x1 - x0) children();
module front_shell() {
  difference() {
    union() {
      difference() { front_shell_v021(); wall_zone(); }
      for (s = SNAPS) snap_at(s) fsnap_arm();
      // 定位裙边
      translate([0, 0, SPLIT - LIP_H]) linear_extrude(LIP_H + 0.01) difference() {
        cavity2d(-FIT);
        cavity2d(-FIT - LIP_T);
        translate([-1, -1]) square([W + 2, LIP_Y0 + 1]);
        for (s = SNAPS) snap_at2(s) translate([-2.5, -SNAP_W / 2 - 0.6]) square([3.5, SNAP_W + 1.2]);
        translate([W - 6, PWR_Y - 8]) square([6, 16]);
      }
      // 电源键槽上半部分的补块（和侧壁齐平，四周 0.1 间隙）
      intersection() {
        pwr_yz(W - WALL, W) difference() {
          translate([PWR_Y - PWR_U[0] / 2 + 0.1, PWR_Z]) square([PWR_U[0] - 0.2, SPLIT - PWR_Z + 0.01]);
          translate([PWR_Y, PWR_Z]) stadium(PWR_U[0] + 0.2, PWR_U[1] + 0.2);
        }
        translate([0, 0, PWR_Z + PWR_U[1] / 2 - 0.3]) body(0, T);
      }
    }
  }
}
module back_cover() {
  difference() {
    union() {
      back_cover_v021();
      intersection() { front_shell_v021(); wall_zone(BACK - 0.01, SPLIT); }
    }
    pwr_yz(W - WALL - 1, W + 1) pwr_slot2d();
    // 上沿外边 0.4 倒角，和前盖之间留一道小 V 缝，指甲能撬开
    difference() {
      translate([-1, -1, SPLIT - SEAM]) cube([W + 2, H + 2, SEAM + 1]);
      hull() {
        translate([0, 0, SPLIT - SEAM - 0.01]) linear_extrude(0.01) outline();
        translate([0, 0, SPLIT]) linear_extrude(0.01) outline(SEAM);
      }
    }
  }
}

module rsq(sz, r) translate([r, r]) offset(r) square([sz[0] - 2 * r, sz[1] - 2 * r]);
// v0.2.1 预览：电源键附近（后盖 + 开关 + 键帽 + 前壳右侧壁一段）
if (part == "pwr3d") intersection() {
  union() { color("#8fb3e0") back_cover(); color("#d0a040") keys_assembled();
    color("#222") translate([PWR_RIB, PWR_Y - SWB / 2, PWR_Z - SWB / 2]) cube([SW_H, SWB, SWB]);
    color("#5a5a5e") intersection() { front_shell(); translate([W - WALL - 0.01, 0, 0]) cube([5, H, BACK + 5]); } }
  translate([W - 16, PWR_Y - 10, -1]) cube([17, 20, T + 2]);
}
