from gen import *
G=2.54
def g(n): return round(n*G,4)
FP=dict(
 R='Resistor_SMD:R_0805_2012Metric_Pad1.20x1.40mm_HandSolder',
 C='Capacitor_SMD:C_0805_2012Metric_Pad1.18x1.45mm_HandSolder',
 C1206='Capacitor_SMD:C_1206_3216Metric_Pad1.33x1.80mm_HandSolder',
 LED='LED_SMD:LED_0805_2012Metric_Pad1.15x1.40mm_HandSolder',
 SOD123='Diode_SMD:D_SOD-123', SMA='Diode_SMD:D_SMA',
 SOT323='Package_TO_SOT_SMD:SOT-323_SC-70', SOT23='Package_TO_SOT_SMD:SOT-23', SOT236='Package_TO_SOT_SMD:SOT-23-6',
 L4018='Inductor_SMD:L_Taiyo-Yuden_NR-40xx_HandSoldering',
 FUSE='Fuse:Fuse_1206_3216Metric_Pad1.42x1.75mm_HandSolder',
 USBC='Connector_USB:USB_C_Receptacle_HRO_TYPE-C-31-M-12',
 # JLC EDA board uses: J10 SHOU HAN TYPE-C 16P QTWT (C5187472, all-SMD shell); SW11-13 TS-1187A-B-A-B (C318884, 1.5mm);
 # SW14 DNP - the power key sits on a side key board wired to J13 pins 4/5.
 PH2='Connector_JST:JST_PH_B2B-PH-K_1x02_P2.00mm_Vertical',
 SD='Connector_Card:microSD_HC_Molex_104031-0811',
 SPDT='Button_Switch_SMD:SW_SPDT_PCM12', KEY='Button_Switch_THT:SW_PUSH_6mm', TACT='Button_Switch_SMD:SW_SPST_TL3342',
 HDR5='Connector_PinHeader_2.54mm:PinHeader_1x05_P2.54mm_Vertical', TP='TestPoint:TestPoint_Pad_D1.5mm',
 ESP='RF_Module:ESP32-S3-WROOM-1', EPD='ereader:EPD_24P_GoldFinger_P0.8mm')  # 0.8mm pitch, 24x 0.45x4mm oval pads; not in BOM
def R(ref,val,x,y,a,b,fp=None,**kw): place(ref,'Device:R',val,x,y,{'1':a,'2':b},fp or FP['R'],extra=kw)
def C(ref,val,x,y,a,b,fp=None,**kw): place(ref,'Device:C',val,x,y,{'1':a,'2':b},fp or FP['C'],extra=kw)
def PF(ref,x,y,net): place(ref,'power:PWR_FLAG','PWR_FLAG',x,y,{'1':net},hide_val=True)

# ===== A. USB-C 输入 =====
text('A. USB-C 输入（USB 2.0，5.1k 下拉，ESD，自恢复保险丝）',g(8),g(8))
place('J10','Connector:USB_C_Receptacle_USB2.0_16P','USB-C 16P',g(20),g(26),
 {'A1':'GND','A4':'VBUS_IN','A5':'CC1','A6':'USB_DP','A7':'USB_DN','A8':'NC','B5':'CC2','B6':'USB_DP','B7':'USB_DN','B8':'NC','S1':'GND'},FP['USBC'])
R('R10','5.1k',g(36),g(40),'CC1','GND'); R('R11','5.1k',g(42),g(40),'CC2','GND')
place('F10','Device:Polyfuse','1.1A',g(48),g(40),{'1':'VBUS_IN','2':'VBUS'},FP['FUSE'])
place('U13','Power_Protection:USBLC6-2SC6','USBLC6-2SC6',g(58),g(26),{'1':'USB_DN','6':'USB_DN','3':'USB_DP','4':'USB_DP','2':'GND','5':'+3V3'},FP['SOT236'])  # VBUS 脚接 +3V3：避免 D+ 上拉经内部二极管抬高 VBUS
C('C20','10uF',g(70),g(40),'VBUS','GND',FP['C1206'])
place('D14','Diode:SMF5.0A','SMF5.0A',g(64),g(40),{'1':'VBUS','2':'GND'},'Diode_SMD:D_SOD-123F',extra={'LCSC':'C2980403'})  # VBUS TVS
PF('#FLG01',g(76),g(36),'VBUS'); PF('#FLG02',g(82),g(36),'GND')

# ===== B. 充电 =====
text('B. 锂电池充电 TP4056（RPROG 3k ≈ 400mA）',g(8),g(52))
place('U11','ereader:TP4056','TP4056',g(24),g(66),{'4':'VBUS','8':'VBUS','1':'GND','2':'PROG','5':'VBAT','7':'CHG_STAT','6':'STDBY','3':'GND','9':'GND'},'Package_SO:SOIC-8-1EP_3.9x4.9mm_P1.27mm_EP2.29x3mm')
R('R12','3k',g(40),g(80),'PROG','GND')
C('C21','10uF',g(46),g(80),'VBAT','GND',FP['C1206'])
place('D11','Device:LED','红 充电',g(54),g(62),{'1':'CHG_STAT','2':'LED_R'},FP['LED'])
# GPIO2 经 BAT54 读 CHRG（内部上拉，低=充电中），避免 CHG_STAT 经红灯被拉到 VBUS 而过压
place('D13','Diode:BAT54','BAT54',g(70),g(56),{'1':'CHG_STAT_IO','3':'CHG_STAT','2':'NC'},FP['SOT23'],extra={'LCSC':'C2931736'})
R('R13','1k',g(62),g(56),'VBUS','LED_R')
place('D12','Device:LED','绿 充满',g(54),g(72),{'1':'STDBY','2':'LED_G'},FP['LED'])
R('R14','1k',g(62),g(76),'VBUS','LED_G')

# ===== C. 电池 / 负载分享 / LDO =====
text('C. 电池、负载分享、3.3V 稳压 RT9080',g(8),g(92))
place('J11','Connector_Generic:Conn_01x02','电池 PH2.0',g(16),g(102),{'1':'VBAT','2':'GND'},FP['PH2'])
place('Q10','Device:Q_PMOS_GSD','AO3401',g(46),g(104),{'1':'VBUS','3':'VBAT','2':'VSYS'},FP['SOT23'])
R('R16','4.7k',g(38),g(114),'VBUS','GND')
place('D10','Device:D_Schottky','SS14',g(56),g(96),{'2':'VBUS','1':'VSYS'},FP['SMA'])
place('U12','ereader:RT9080-33GJ5','RT9080-33GJ5',g(70),g(104),{'1':'VSYS','3':'VSYS','2':'GND','5':'+3V3'},'Package_TO_SOT_SMD:TSOT-23-5',extra={'LCSC':'C841192'})
C('C22','10uF',g(60),g(114),'VSYS','GND',FP['C1206']); C('C38','22uF',g(64),g(114),'VSYS','GND',FP['C1206'])
C('C23','22uF',g(80),g(114),'+3V3','GND',FP['C1206'])
C('C24','100nF',g(86),g(114),'+3V3','GND')
PF('#FLG03',g(64),g(96),'VSYS'); PF('#FLG04',g(88),g(100),'+3V3')
text('电量检测（1M/1M）与 USB 检测',g(8),g(124),1.5)
R('R17','1M',g(14),g(132),'VBAT','VBAT_ADC'); R('R18','1M',g(14),g(142),'VBAT_ADC','GND'); C('C25','100nF',g(22),g(142),'VBAT_ADC','GND')
R('R19','100k',g(34),g(132),'VBUS','VBUS_DET'); R('R20','150k',g(34),g(142),'VBUS_DET','GND')

# ===== D. 主控 =====
text('D. 主控 ESP32-S3-WROOM-1-N16R8（GPIO35/36/37 被 Octal PSRAM 占用）',g(110),g(8))
esp={'1':'GND','40':'GND','41':'GND','2':'+3V3','3':'EN','27':'IO0','39':'VBAT_ADC','38':'CHG_STAT_IO','15':'NC',
 '4':'KEY_PREV','5':'KEY_OK','6':'KEY_NEXT','7':'KEY_POWER','12':'EPD_RST','17':'EPD_DC','18':'EPD_CS','19':'EPD_DIN','20':'EPD_SCK','21':'EPD_BUSY',
 '22':'SD_CLK','8':'SD_CMD','9':'SD_D0','10':'SD_D1','11':'SD_D2','23':'SD_D3','13':'USB_DN','14':'USB_DP',
 '37':'U0TXD','36':'U0RXD','28':'NC','29':'NC','30':'NC','31':'VBUS_DET','32':'SD_PWR_EN','33':'EPD_PWR_EN','34':'SD_CD','35':'NC','26':'NC','16':'NC','24':'NC','25':'NC'}
place('U10','RF_Module:ESP32-S3-WROOM-1','ESP32-S3-WROOM-1-N16R8',g(140),g(40),esp,FP['ESP'])
C('C26','22uF',g(168),g(20),'+3V3','GND',FP['C1206']); C('C27','100nF',g(174),g(20),'+3V3','GND')
R('R21','10k',g(112),g(64),'+3V3','EN'); C('C28','1uF',g(118),g(64),'EN','GND')
place('SW15','Switch:SW_Push','RESET',g(126),g(74),{'1':'EN','2':'GND'},FP['TACT'])
R('R22','10k',g(140),g(64),'+3V3','IO0')
place('SW16','Switch:SW_Push','BOOT',g(148),g(74),{'1':'IO0','2':'GND'},FP['TACT'])
for i,(r,n) in enumerate([('TP10','U0TXD'),('TP11','U0RXD'),('TP12','+3V3'),('TP13','GND')]):
    place(r,'Connector:TestPoint',n,g(164+i*6),g(70),{'1':n},FP['TP'])

# ===== E. 按键 =====
text('E. 按键（低有效，100k 上拉 + 100nF 去抖 + 1k 串联，ext1 唤醒）',g(110),g(86))
keys=[('PREV','左'),('OK','Home'),('NEXT','右'),('POWER','电源')]
for i,(k,cn) in enumerate(keys):
    x=g(112+i*16)
    R(f'R{23+i*2}','100k',x,g(96),'+3V3',f'KEY_{k}_RAW')
    C(f'C{29+i}','100nF',x+g(5),g(106),f'KEY_{k}_RAW','GND')
    R(f'R{24+i*2}','1k',x,g(106),f'KEY_{k}_RAW',f'KEY_{k}')
    place(f'SW{11+i}','Switch:SW_Push',f'{cn}键',x+g(4),g(118),{'1':f'KEY_{k}_RAW','2':'GND'},FP['KEY'])
place('J13','Connector_Generic:Conn_01x05','外接按键（可选）',g(186),g(108),{'1':'KEY_PREV_RAW','2':'KEY_OK_RAW','3':'KEY_NEXT_RAW','4':'KEY_POWER_RAW','5':'GND'},FP['HDR5'])

# ===== F. SD 卡 =====
text('F. microSD（4-bit SDMMC，Q11 断电，上拉接 SD_3V3）',g(210),g(8))
place('Q11','Device:Q_PMOS_GSD','AO3401',g(220),g(24),{'1':'SD_PWR_G','2':'+3V3','3':'SD_3V3'},FP['SOT23'])
R('R31','100k',g(212),g(32),'+3V3','SD_PWR_G')
# 缓启：栅极串 10k、G-S 并 100nF（约 1ms），限制上电浪涌
R('R41','10k',g(212),g(40),'SD_PWR_G','SD_PWR_EN'); C('C36','100nF',g(206),g(32),'+3V3','SD_PWR_G')
C('C33','10uF',g(230),g(32),'SD_3V3','GND',FP['C1206']); C('C34','100nF',g(236),g(32),'SD_3V3','GND')
for i,n in enumerate(['SD_CMD','SD_D0','SD_D1','SD_D2','SD_D3']):
    R(f'R{32+i}','10k',g(244+i*5),g(32),'SD_3V3',n)
R('R37','33',g(274),g(32),'SD_CLK','SD_CLK_C')
place('J12','Connector:Micro_SD_Card','microSD 自弹',g(250),g(56),{'1':'SD_D2','2':'SD_D3','3':'SD_CMD','4':'SD_3V3','5':'SD_CLK_C','6':'GND','7':'SD_D0','8':'SD_D1','9':'GND'},FP['SD'])
# 卡检测：TF-01A 第 9 脚 CD 接 GPIO41（KiCad 符号无 CD 脚，这里只放上拉/滤波；嘉立创版在 J12.9 上连线）
R('R40','1M',g(268),g(48),'+3V3','SD_CD'); C('C35','100nF',g(274),g(48),'SD_CD','GND')

# ===== G. 屏幕电源与升压（照抄验证板 V1.0） =====
text('G. 墨水屏电源开关 + 升压（元件值照抄「华为墨水屏驱动板 V1.0」）',g(210),g(76))
place('Q12','Device:Q_PMOS_GSD','AO3401',g(220),g(92),{'1':'EPD_PWR_G','2':'+3V3','3':'EPD_3V3'},FP['SOT23'])
R('R38','100k',g(212),g(100),'+3V3','EPD_PWR_G')
R('R42','10k',g(212),g(108),'EPD_PWR_G','EPD_PWR_EN'); C('C37','100nF',g(206),g(100),'+3V3','EPD_PWR_G')
R('R39','0R',g(232),g(100),'+3V3','EPD_3V3',Note='DNP：补焊用，Q12 异常时短接')
C('C1','4.7uF',g(240),g(100),'EPD_3V3','GND',FP['C1206'],LCSC='C51205')
place('L1','Device:L','47uH NR4018T470M',g(248),g(90),{'1':'EPD_3V3','2':'SWN'},FP['L4018'],extra={'LCSC':'C223059'})
place('Q1','Device:Q_NMOS_GSD','SI1308EDL-T1-GE3',g(258),g(104),{'1':'GDR','3':'SWN','2':'RESE'},FP['SOT323'],extra={'LCSC':'C469327'})
R('R1','10k',g(250),g(112),'GDR','GND',LCSC='C38522'); R('R2','2.2',g(262),g(116),'RESE','GND',LCSC='C137549')
place('D1','Device:D_Schottky','MBR0530T1G',g(272),g(92),{'2':'SWN','1':'PREVGH'},FP['SOD123'],extra={'LCSC':'C82046'})
C('C10','4.7uF 50V',g(282),g(100),'PREVGH','GND',LCSC='C2991173')
C('C11','4.7uF 50V',g(272),g(106),'SWN','NEGP',LCSC='C2991173')
place('D2','Device:D_Schottky','MBR0530T1G',g(282),g(114),{'2':'NEGP','1':'GND'},FP['SOD123'],extra={'LCSC':'C82046'})
place('D3','Device:D_Schottky','MBR0530T1G',g(272),g(122),{'2':'PREVGL','1':'NEGP'},FP['SOD123'],extra={'LCSC':'C82046'})
C('C12','4.7uF 50V',g(282),g(128),'PREVGL','GND',LCSC='C2991173')
PF('#FLG05',g(244),g(84),'EPD_3V3')

text('H. 墨水屏 24P 金手指（脚序照抄验证板 P1）',g(210),g(138))
epd={'1':'NC','2':'GDR','3':'RESE','4':'EPD_P4','5':'EPD_P5','6':'NC','7':'NC','8':'GND','9':'EPD_BUSY','10':'EPD_RST','11':'EPD_DC','12':'EPD_CS','13':'EPD_SCK','14':'EPD_DIN',
     '15':'EPD_3V3','16':'EPD_3V3','17':'GND','18':'EPD_P18','19':'EPD_P19','20':'EPD_P20','21':'PREVGH','22':'EPD_P22','23':'PREVGL','24':'EPD_P24'}
place('P1','Connector_Generic:Conn_01x24','24P 金手指 0.8mm',g(236),g(170),epd,FP['EPD'])
for i,(ref,net) in enumerate([('C2','EPD_3V3'),('C13','EPD_3V3'),('C3','EPD_P4'),('C4','EPD_P5'),('C5','EPD_P18'),('C6','EPD_P19'),('C7','EPD_P20'),('C8','EPD_P22'),('C9','EPD_P24')]):
    C(ref,'1uF 50V',g(252+i*5),g(180) if ref not in ('C2','C13') else g(160),net,'GND',LCSC='C28323')
write('ereader-main.kicad_sch','墨水屏阅读器主板')
print('ok',len(refs))
