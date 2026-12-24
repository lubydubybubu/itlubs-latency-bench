"""Part numbers for the v0.9 BOM (JLCPCB / LCSC).

LCSC codes were looked up in the JLCPCB parts library on 2026-12-16 (rev C additions
OPA354AIDBVR, 1812L300/24SLER, PZ254V-12-8P, Keystone 5001 on 2026-12-17; 330k
0603WAF3303T5E, 10M 0603WAF1005T5E and 18R 0402WGF180JTCE on 2026-12-17, hardware/sim changes;
OPA365AIDBVR on 2026-12-17, replacing OPA354AIDBVR C36384 at 0 stock; v1.0 reference device
CH32V305RBT6, 47k, 68k, PZ254V 1x06 / 2x03 headers on 2026-12-23; 10k 0402 BOOT1 pull-down
0402WGF1002TCE on 2026-12-23; v1.1 cost pass on 2026-12-24: basic LEDs
KT-0603R / KT-0603W, preferred-extended BAT54S / SMAJ15A / SMAJ18A, one 150 uF 25 V bulk part, SW1
removed) (stock and
basic/extended status change; re-check before ordering).  'smt': True = JLCPCB
SMT assembly; False = through-hole, hand-soldered by the owner (or JLCPCB THT
assembly at extra cost).  An empty 'lcsc' means no stocked exact match was found.
"""

# key: (value, footprint name) -> part
_BY_VALUE = {
    # ---------------- resistors 0603 1% (all JLC basic)
    ("1k", "R_0603_1608Metric"): dict(mpn="0603WAF1001T5E", mfr="UNI-ROYAL", lcsc="C21190"),
    ("10k", "R_0603_1608Metric"): dict(mpn="0603WAF1002T5E", mfr="UNI-ROYAL", lcsc="C25804"),
    ("100k", "R_0603_1608Metric"): dict(mpn="0603WAF1003T5E", mfr="UNI-ROYAL", lcsc="C25803"),
    ("1M", "R_0603_1608Metric"): dict(mpn="0603WAF1004T5E", mfr="UNI-ROYAL", lcsc="C22935"),
    ("330k", "R_0603_1608Metric"): dict(mpn="0603WAF3303T5E", mfr="UNI-ROYAL", lcsc="C23137"),
    ("10M", "R_0603_1608Metric"): dict(mpn="0603WAF1005T5E", mfr="UNI-ROYAL", lcsc="C7250"),
    ("18", "R_0402_1005Metric"): dict(mpn="0402WGF180JTCE", mfr="UNI-ROYAL", lcsc="C25084"),
    ("10k", "R_0402_1005Metric"): dict(mpn="0402WGF1002TCE", mfr="UNI-ROYAL", lcsc="C25744"),
    ("5.1k", "R_0603_1608Metric"): dict(mpn="0603WAF5101T5E", mfr="UNI-ROYAL", lcsc="C23186"),
    ("22", "R_0603_1608Metric"): dict(mpn="0603WAF220JT5E", mfr="UNI-ROYAL", lcsc="C23345"),
    ("100", "R_0603_1608Metric"): dict(mpn="0603WAF1000T5E", mfr="UNI-ROYAL", lcsc="C22775"),
    ("12k", "R_0603_1608Metric"): dict(mpn="0603WAF1202T5E", mfr="UNI-ROYAL", lcsc="C22790"),
    ("12k 1%", "R_0603_1608Metric"): dict(mpn="0603WAF1202T5E", mfr="UNI-ROYAL", lcsc="C22790"),
    ("27k", "R_0603_1608Metric"): dict(mpn="0603WAF2702T5E", mfr="UNI-ROYAL", lcsc="C22967"),
    ("82k", "R_0603_1608Metric"): dict(mpn="0603WAF8202T5E", mfr="UNI-ROYAL", lcsc="C23254"),
    ("30k", "R_0603_1608Metric"): dict(mpn="0603WAF3002T5E", mfr="UNI-ROYAL", lcsc="C22984"),
    ("33k", "R_0603_1608Metric"): dict(mpn="0603WAF3302T5E", mfr="UNI-ROYAL", lcsc="C4216"),
    ("47k", "R_0603_1608Metric"): dict(mpn="0603WAF4702T5E", mfr="UNI-ROYAL", lcsc="C25819"),
    ("68k", "R_0603_1608Metric"): dict(mpn="0603WAF6802T5E", mfr="UNI-ROYAL", lcsc="C23231"),
    ("220 DNP", "R_0603_1608Metric"): dict(mpn="0603WAF2200T5E", mfr="UNI-ROYAL", lcsc="C22962"),
    ("220", "R_0603_1608Metric"): dict(mpn="0603WAF2200T5E", mfr="UNI-ROYAL", lcsc="C22962"),
    # ---------------- capacitors
    ("100nF", "C_0603_1608Metric"): dict(mpn="CC0603KRX7R9BB104", mfr="YAGEO", lcsc="C14663"),
    ("1uF", "C_0603_1608Metric"): dict(mpn="CL10A105KB8NNNC", mfr="Samsung Electro-Mechanics", lcsc="C15849"),
    ("2.2uF", "C_0603_1608Metric"): dict(mpn="CL10A225KO8NNNC", mfr="Samsung Electro-Mechanics", lcsc="C23630"),
    ("4.7nF", "C_0603_1608Metric"): dict(mpn="0603B472K500NT", mfr="FH", lcsc="C53987"),
    ("12pF", "C_0603_1608Metric"): dict(mpn="CL10C120JB8NNNC", mfr="Samsung Electro-Mechanics", lcsc="C38523"),
    ("18pF", "C_0603_1608Metric"): dict(mpn="CL10C180JB8NNNC", mfr="Samsung Electro-Mechanics", lcsc="C1647"),
    ("10uF", "C_0805_2012Metric"): dict(mpn="CL21A106KAYNNNE", mfr="Samsung Electro-Mechanics", lcsc="C15850"),
    ("22uF", "C_0805_2012Metric"): dict(mpn="CL21A226MAQNNNE", mfr="Samsung Electro-Mechanics", lcsc="C45783"),
    ("4.7uF", "C_0805_2012Metric"): dict(mpn="CL21A475KAQNNNE", mfr="Samsung Electro-Mechanics", lcsc="C1779"),
    # v1.1: C26 (DUT VBUS, >= 120 uF per USB 2.0) 150 uF 25 V (was 150 uF 10 V C970688, stock 134);
    # C51 (DRV8871 VM, 12 V) shared it until review round 1 (was 47 uF 25 V C970677 in v1.0).
    # v1.1 review r1: C51 (DRV8871 VM) off the RVT part (ripple rating 135 mA at >= 10 kHz vs ~1 A rms
    # of EM chopping at ITRIP) onto Lelon HBO151M1ETR-0608 hybrid (C23692907).  Review r2: with ITRIP
    # at its 69 kV / 29.7k maximum and 50 % chopping the HBO is at 0.93x its rating, so C51 is now
    # the CapXon PM solid polymer 100 uF 25 V (ESR <= 30 mohm, 2.67 A rms at 100 kHz / 105 C, x0.7 at
    # 10-100 kHz): 1.58x at the worst case (hardware/sim, C51 ripple sweep).  6.3x7.7 mm, same land.
    ("100uF 25V polymer", "CP_Elec_6.3x7.7"): dict(mpn="PM101M025E077PTR", mfr="CapXon",
                                                   note="conductive polymer solid, C51 DRV8871 VM", lcsc="C2858382"),
    ("150uF 25V", "CP_Elec_6.3x7.7"): dict(mpn="RVT25V150M6X8", mfr="JIERR", note="6.3x7.7 mm, C26 DUT VBUS", lcsc="C49233127"),
    ("330uF 35V", "CP_Radial_D10.0mm_P5.00mm"): dict(mpn="PA35V330M10x12", mfr="JIERR", lcsc="C46550428", smt=False),
    ("220uF 25V", "CP_Radial_D8.0mm_P3.50mm"): dict(mpn="220uF 25V radial D8 P3.5", lcsc="", smt=False),
    # ---------------- misc passives
    ("600R@100MHz", "L_0603_1608Metric"): dict(mpn="GZ1608D601TF", mfr="Sunlord", lcsc="C1002"),
    # v1.1: JLC basic LEDs (were extended NCD0603G1 / NCD0603B1)
    ("red", "LED_0603_1608Metric"): dict(mpn="KT-0603R", mfr="Hubei KENTO Elec", lcsc="C2286"),
    ("white", "LED_0603_1608Metric"): dict(mpn="KT-0603W", mfr="Hubei KENTO Elec", lcsc="C2290"),
    ("25MHz", "Crystal_SMD_3225-4Pin_3.2x2.5mm"): dict(mpn="X322525MOB4SI", mfr="YXC Crystal Oscillators", lcsc="C9006"),
    ("24MHz", "Crystal_SMD_3225-4Pin_3.2x2.5mm"): dict(mpn="X322524MOB4SI", mfr="YXC Crystal Oscillators", lcsc="C70590"),
    ("1.5A hold", "Fuse_1206_3216Metric"): dict(mpn="K1206L150AR", mfr="KUU", note="6 V", lcsc="C2892425"),
    ("1.5A hold", "Fuse_1812_4532Metric"): dict(mpn="1812L150/24GR", mfr="LUTE", note="24 V", lcsc="C22392774"),
    ("3A hold", "Fuse_1812_4532Metric"): dict(mpn="1812L300/24SLER", mfr="Littelfuse", note="24 V, 6 A trip", lcsc="C1512049"),
    # ---------------- semiconductors
    ("STM32H743VIT6", "LQFP-100_14x14mm_P0.5mm"): dict(mpn="STM32H743VIT6TR", mfr="ST", lcsc="C5271084"),  # tape & reel; C114409 (tray) had 2 in stock
    ("CH32V305RBT6", "LQFP-64_10x10mm_P0.5mm"): dict(mpn="CH32V305RBT6", mfr="WCH", note="LQFP-64M", lcsc="C5187529"),
    ("USB3300-EZK", "QFN-32-1EP_5x5mm_P0.5mm_EP3.45x3.45mm"): dict(mpn="USB3300-EZK-TR", mfr="MICROCHIP", lcsc="C108383"),
    ("TPS2051C", "SOT-23-5"): dict(mpn="TPS2051CDBVR", mfr="TI", lcsc="C129581"),
    ("TMUX1101", "SOT-23-5"): dict(mpn="TMUX1101DBVR", mfr="TI", lcsc="C1852057"),
    ("TLV3501", "SOT-23-6"): dict(mpn="TLV3501AIDBVR", mfr="TI", lcsc="C193413"),
    ("OPA365", "SOT-23-5"): dict(mpn="OPA365AIDBVR", mfr="TI", lcsc="C96626"),
    ("USBLC6-2SC6", "SOT-23-6"): dict(mpn="USBLC6-2SC6", mfr="ST", lcsc="C7519"),
    ("AMS1117-3.3", "SOT-223-3_TabPin2"): dict(mpn="AMS1117-3.3", mfr="Advanced Monolithic Systems", lcsc="C6186"),
    ("DRV8871", "Texas_HTSOP-8-1EP_3.9x4.9mm_P1.27mm_EP2.95x4.9mm_Mask2.4x3.1mm_ThermalVias"):
        dict(mpn="DRV8871DDAR", mfr="TI", lcsc="C75864"),
    ("74AHCT1G125", "SOT-23-5"): dict(mpn="74AHCT1G125GV", mfr="MDD(Microdiode Semiconductor)", lcsc="C52140417"),
    ("BUK9M15-60EX", "LFPAK33"): dict(mpn="BUK9M15-60EX", mfr="Nexperia", lcsc="C550010"),
    # v1.1: JLC preferred extended (no loading fee with Economic PCBA), same ratings and pinout
    ("BAT54S", "SOT-23"): dict(mpn="BAT54S", mfr="R+O", note="was listed as HJC", lcsc="C7420333"),
    ("ESD9B5.0ST5G", "D_SOD-923"): dict(mpn="ESD9B5.0ST5G", mfr="onsemi", lcsc="C111566"),
    ("CPC1017N DNP", "SOP-4_3.8x4.1mm_P2.54mm"): dict(mpn="CPC1017NTR", mfr="Littelfuse/IXYS", lcsc="C81521"),
    ("SS34", "D_SMA"): dict(mpn="SS34", mfr="MDD(Microdiode Semiconductor)", lcsc="C8678"),
    ("SMAJ15A", "D_SMA"): dict(mpn="SMAJ15A", mfr="R+O", note="was listed as HJC", lcsc="C19077535"),
    ("SMAJ18A", "D_SMA"): dict(mpn="SMAJ18A", mfr="R+O", note="was listed as HJC", lcsc="C19077538"),
}

_BY_FOOTPRINT = {
    "USB_C_Receptacle_HRO_TYPE-C-31-M-12": dict(mpn="TYPE-C-31-M-12", mfr="Korean Hroparts Elec", lcsc="C165948"),
    "USB_A_Molex_67643_Horizontal": dict(mpn="676430910", mfr="MOLEX", note="was listed as Molex 67643-0910", lcsc="C2798029", smt=False),
    "BarrelJack_CUI_PJ-063AH_Horizontal": dict(mpn="PJ-063AH", mfr="Same Sky/CUI", note="was listed as CUI PJ-063AH", lcsc="C22434582", smt=False),
    "TerminalBlock_Phoenix_MKDS-1,5-2-5.08_1x02_P5.08mm_Horizontal":
        dict(mpn="KF128-5.08-2P-AA", mfr="Cixi Kefa Elec", note="MKDS 1,5/2-5.08 compatible", lcsc="C474952", smt=False),
    "PinHeader_1x02_P2.54mm_Vertical": dict(mpn="PZ254V-11-02P", mfr="XFCN", lcsc="C492401", smt=False),
    "PinHeader_1x03_P2.54mm_Vertical": dict(mpn="PZ254V-11-03P", mfr="XFCN", lcsc="C2937625", smt=False),
    "PinHeader_2x04_P2.54mm_Vertical": dict(mpn="PZ254V-12-8P", mfr="XFCN", lcsc="C492421", smt=False),
    "PinHeader_2x03_P2.54mm_Vertical": dict(mpn="PZ254V-12-6P", mfr="XFCN", lcsc="C492420", smt=False),
    "PinHeader_1x06_P2.54mm_Vertical": dict(mpn="PZ254V-11-06P", mfr="XFCN", lcsc="C492405", smt=False),
    "TestPoint_Keystone_5000-5004_Miniature": dict(mpn="5001", mfr="Keystone", note="black", lcsc="C238122", smt=False),
    "PinHeader_2x05_P1.27mm_Vertical": dict(mpn="2x5 1.27 mm THT header (SWD)", lcsc="", smt=False),
    "TestPoint_Pad_D1.5mm": dict(mpn="(copper pad)", lcsc="", smt=False, nopart=True),
    "SolderJumper-2_P1.3mm_Open_RoundedPad1.0x1.5mm": dict(mpn="(solder jumper, open)", lcsc="", smt=False,
                                                           nopart=True),
    "MountingHole_3.2mm_M3": dict(mpn="(hole)", lcsc="", smt=False, nopart=True),
}


def lcsc_for(ref, value, footprint):
    name = footprint.split(":")[-1]
    if name.endswith("_EdgeTrim"):          # v1.1 project-library copies (tools/edge_footprints.py)
        name = name[:-len("_EdgeTrim")]
    part = dict(_BY_VALUE.get((value, name)) or _BY_FOOTPRINT.get(name) or {})
    part.setdefault("smt", True)
    part.setdefault("lcsc", "")
    part.setdefault("mpn", "")
    return part
