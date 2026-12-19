# -*- coding: utf-8 -*-
"""生成 EdgeFusion Smart NVR 中文项目汇报 PPT（全部流程图为可编辑原生形状）。"""
from pathlib import Path
from pptx import Presentation
from pptx.util import Inches, Pt
from pptx.dml.color import RGBColor
from pptx.enum.shapes import MSO_SHAPE, MSO_CONNECTOR
from pptx.enum.text import PP_ALIGN, MSO_ANCHOR, MSO_AUTO_SIZE
from pptx.enum.dml import MSO_LINE_DASH_STYLE
from pptx.oxml.xmlchemy import OxmlElement
from pptx.oxml.ns import qn

OUT_DIR = Path(__file__).resolve().parent
OUT_FILE = OUT_DIR / "EdgeFusion_Smart_NVR_项目汇报.pptx"

prs = Presentation()
prs.slide_width = Inches(13.333333)
prs.slide_height = Inches(7.5)
BLANK = prs.slide_layouts[6]

# 统一视觉规范
C = {
    "navy": "102A43", "navy2": "173F5F", "ink": "172B4D", "muted": "62748A",
    "bg": "F4F7FB", "white": "FFFFFF", "line": "D9E2EC", "blue": "2F6BFF",
    "blue_l": "EAF0FF", "teal": "0E9F9A", "teal_l": "E5F7F5",
    "purple": "7656D6", "purple_l": "F0EBFF", "amber": "D98B18", "amber_l": "FFF4DB",
    "red": "D94B64", "red_l": "FDECEF", "green": "2C9A62", "green_l": "E8F6EE",
    "slate": "40566E", "muted_l": "8FA3B8", "dark_bg": "0B1F33", "dark_card": "12314B", "dark_line": "31506A",
}
FONT = "Microsoft YaHei"
FONT_EN = "Aptos"


def rgb(hexstr):
    return RGBColor.from_string(C.get(hexstr, hexstr).replace("#", ""))


def set_font(run, name=FONT, size=None, bold=None):
    """同时写拉丁 / 中文 / 复杂文种三种字体。font.name 只写 a:latin，中文会落到主题字体（宋体）"""
    run.font.name = name
    if size is not None: run.font.size = Pt(size)
    if bold is not None: run.font.bold = bold
    rPr = run._r.get_or_add_rPr()
    prev = rPr.find(qn("a:latin"))
    for tag in ("a:ea", "a:cs"):
        el = rPr.find(qn(tag))
        if el is None:
            el = OxmlElement(tag); prev.addnext(el)
        el.set("typeface", name); prev = el


def elbow(slide, pts, color="blue", width=1.6, dash=None, end=True, begin=False):
    """折线连线：pts 是拐点列表，只有最后一段带箭头"""
    for (x1, y1), (x2, y2) in zip(pts, pts[1:-1]):
        line(slide, x1, y1, x2, y2, color, width, dash)
    if len(pts) >= 2:
        arrow(slide, pts[-2][0], pts[-2][1], pts[-1][0], pts[-1][1], color, width, dash, end, begin)


def set_bg(slide, color):
    fill = slide.background.fill
    fill.solid(); fill.fore_color.rgb = rgb(color)


def shape(slide, x, y, w, h, fill="white", line="line", radius=True, lw=1.0, shape_type=None):
    st = shape_type or (MSO_SHAPE.ROUNDED_RECTANGLE if radius else MSO_SHAPE.RECTANGLE)
    s = slide.shapes.add_shape(st, Inches(x), Inches(y), Inches(w), Inches(h))
    s.fill.solid(); s.fill.fore_color.rgb = rgb(fill)
    if line is None:
        s.line.fill.background()
    else:
        s.line.color.rgb = rgb(line); s.line.width = Pt(lw)
    return s


def textbox(slide, x, y, w, h, text, size=16, color="ink", bold=False,
            align=PP_ALIGN.LEFT, valign=MSO_ANCHOR.TOP, font=FONT,
            margin=0.03, line_spacing=1.08, italic=False):
    tb = slide.shapes.add_textbox(Inches(x), Inches(y), Inches(w), Inches(h))
    tf = tb.text_frame
    tf.clear(); tf.word_wrap = True; tf.auto_size = MSO_AUTO_SIZE.NONE
    tf.margin_left = tf.margin_right = Inches(margin)
    tf.margin_top = tf.margin_bottom = Inches(margin)
    tf.vertical_anchor = valign
    lines = str(text).split("\n")
    for i, line in enumerate(lines):
        p = tf.paragraphs[0] if i == 0 else tf.add_paragraph()
        p.text = line; p.alignment = align; p.space_after = Pt(0); p.space_before = Pt(0)
        p.line_spacing = line_spacing
        for r in p.runs:
            set_font(r, font, size, bold)
            r.font.italic = italic; r.font.color.rgb = rgb(color)
    return tb


def shape_text(s, text, size=14, color="ink", bold=False, align=PP_ALIGN.CENTER,
               valign=MSO_ANCHOR.MIDDLE, margin=0.08, line_spacing=1.0):
    tf = s.text_frame
    tf.clear(); tf.word_wrap = True; tf.auto_size = MSO_AUTO_SIZE.NONE
    tf.margin_left = tf.margin_right = Inches(margin)
    tf.margin_top = tf.margin_bottom = Inches(margin)
    tf.vertical_anchor = valign
    for i, line in enumerate(str(text).split("\n")):
        p = tf.paragraphs[0] if i == 0 else tf.add_paragraph()
        p.text = line; p.alignment = align; p.space_after = Pt(0); p.space_before = Pt(0)
        p.line_spacing = line_spacing
        for r in p.runs:
            set_font(r, FONT, size, bold); r.font.color.rgb = rgb(color)
    return s


def label(slide, x, y, w, text, fill="blue_l", color="blue", size=10.5, line=None):
    s = shape(slide, x, y, w, 0.3, fill, line, True)
    shape_text(s, text, size, color, True, margin=0.02)
    return s


def arrow(slide, x1, y1, x2, y2, color="blue", width=1.8, dash=None, end=True, begin=False):
    c = slide.shapes.add_connector(MSO_CONNECTOR.STRAIGHT, Inches(x1), Inches(y1), Inches(x2), Inches(y2))
    c.line.color.rgb = rgb(color); c.line.width = Pt(width)
    if dash:
        c.line.dash_style = dash
    ln = c.line._get_or_add_ln()
    if end:
        e = OxmlElement("a:tailEnd"); e.set("type", "triangle"); e.set("w", "sm"); e.set("len", "sm"); ln.append(e)
    if begin:
        e = OxmlElement("a:headEnd"); e.set("type", "triangle"); e.set("w", "sm"); e.set("len", "sm"); ln.append(e)
    return c


def line(slide, x1, y1, x2, y2, color="line", width=1.0, dash=None):
    return arrow(slide, x1, y1, x2, y2, color, width, dash, end=False)


def node(slide, x, y, w, h, title, subtitle="", kind="process", title_size=14, sub_size=10.5):
    styles = {
        "process": ("blue_l", "blue", "ink"),
        "external": ("purple_l", "purple", "purple"),
        "data": ("teal_l", "teal", "teal"),
        "storage": ("amber_l", "amber", "ink"),
        "neutral": ("white", "line", "ink"),
        "danger": ("red_l", "red", "red"),
        "success": ("green_l", "green", "green"),
        "dark": ("dark_card", "dark_line", "white"),
    }
    fill, border, title_color = styles[kind]
    s = shape(slide, x, y, w, h, fill, border, True, 1.1)
    tf = s.text_frame; tf.clear(); tf.word_wrap = True; tf.auto_size = MSO_AUTO_SIZE.NONE
    tf.margin_left = tf.margin_right = Inches(0.09); tf.margin_top = tf.margin_bottom = Inches(0.06)
    tf.vertical_anchor = MSO_ANCHOR.MIDDLE
    p = tf.paragraphs[0]; p.text = title; p.alignment = PP_ALIGN.CENTER; p.space_after = Pt(2)
    for r in p.runs:
        set_font(r, FONT, title_size, True); r.font.color.rgb = rgb(title_color)
    if subtitle:
        p = tf.add_paragraph(); p.text = subtitle; p.alignment = PP_ALIGN.CENTER; p.space_after = Pt(0); p.line_spacing = 1.0
        for r in p.runs:
            set_font(r, FONT, sub_size); r.font.color.rgb = rgb("slate" if kind != "dark" else "line")
    return s


def decision(slide, x, y, w, h, text, size=11.5):
    s = shape(slide, x, y, w, h, "white", "amber", False, 1.2, MSO_SHAPE.DIAMOND)
    shape_text(s, text, size, "ink", True, margin=0.04)
    return s


def base_slide(title, section, subtitle="", dark=False):
    slide = prs.slides.add_slide(BLANK)
    set_bg(slide, "dark_bg" if dark else "bg")
    textbox(slide, 0.58, 0.28, 4.0, 0.28, section.upper(), 10.5, "teal" if not dark else "teal", True)
    textbox(slide, 0.56, 0.57, 12.15, 0.5, title, 25, "white" if dark else "navy", True)
    if subtitle:
        textbox(slide, 0.58, 1.08, 12.0, 0.34, subtitle, 11.5, "line" if dark else "muted")
    n = len(prs.slides)
    if n > 1:
        textbox(slide, 0.58, 7.12, 5.5, 0.2, "EDGEFUSION SMART NVR  ·  项目汇报", 8.5, "muted" if not dark else "muted_l")
        textbox(slide, 12.15, 7.08, 0.55, 0.24, f"{n:02d}", 9.5, "muted" if not dark else "line", True, PP_ALIGN.RIGHT)
        line(slide, 0.58, 7.0, 12.75, 7.0, "line" if not dark else "dark_line", 0.7)
    return slide


def card(slide, x, y, w, h, title, body, accent="blue", dark=False, title_size=14, body_size=11.5):
    s = shape(slide, x, y, w, h, "dark_card" if dark else "white", "dark_line" if dark else "line", True)
    shape(slide, x, y, 0.06, h, accent, None, False)
    textbox(slide, x+0.18, y+0.16, w-0.32, 0.34, title, title_size, "white" if dark else "navy", True)
    textbox(slide, x+0.18, y+0.56, w-0.32, h-0.68, body, body_size, "line" if dark else "slate", False, line_spacing=1.14)
    return s


def meta_strip(slide, items, y=5.98):
    # 每项为 (标签, 内容)，固定 5 列，回答触发/输入/输出/存储/下游。
    gap = 0.12; total_w = 12.17; x0 = 0.58; w = (total_w-gap*(len(items)-1))/len(items)
    for i, (k, v) in enumerate(items):
        x = x0+i*(w+gap)
        shape(slide, x, y, w, 0.83, "white", "line", True)
        textbox(slide, x+0.12, y+0.08, w-0.24, 0.25, k, 9.5, "blue", True, margin=0.0)
        textbox(slide, x+0.12, y+0.33, w-0.24, 0.4, v, 10.5, "ink", True, valign=MSO_ANCHOR.MIDDLE, line_spacing=1.0)


def bullet_list(slide, x, y, w, items, size=12, color="ink", bullet_color="teal", row_h=0.43):
    for i, t in enumerate(items):
        yy = y+i*row_h
        shape(slide, x, yy+0.12, 0.08, 0.08, bullet_color, None, True, shape_type=MSO_SHAPE.OVAL)
        textbox(slide, x+0.17, yy, w-0.17, row_h, t, size, color, False, valign=MSO_ANCHOR.MIDDLE)


def table(slide, x, y, w, h, data, col_widths=None, header_fill="navy", font_size=10.5):
    rows, cols = len(data), len(data[0])
    tbl = slide.shapes.add_table(rows, cols, Inches(x), Inches(y), Inches(w), Inches(h)).table
    if col_widths:
        for i, cw in enumerate(col_widths): tbl.columns[i].width = Inches(cw)
    for r in range(rows):
        for c in range(cols):
            cell = tbl.cell(r,c)
            cell.margin_left = cell.margin_right = Inches(0.08)
            cell.margin_top = cell.margin_bottom = Inches(0.04)
            cell.fill.solid(); cell.fill.fore_color.rgb = rgb(header_fill if r == 0 else ("white" if r%2 else "bg"))
            cell.text = str(data[r][c])
            cell.vertical_anchor = MSO_ANCHOR.MIDDLE
            for p in cell.text_frame.paragraphs:
                p.alignment = PP_ALIGN.LEFT; p.space_after = Pt(0); p.line_spacing = 1.0
                for rr in p.runs:
                    set_font(rr, FONT, font_size if r else font_size+0.5)
                    rr.font.bold = (r == 0); rr.font.color.rgb = rgb("white" if r == 0 else "ink")
    return tbl


# 01 封面
s = prs.slides.add_slide(BLANK); set_bg(s, "dark_bg")
# 装饰网格与光圈
for xx in [8.5, 9.25, 10.0, 10.75, 11.5, 12.25]:
    line(s, xx, 0.0, xx, 7.5, "dark_line", 0.45)
for yy in [0.7, 1.45, 2.2, 2.95, 3.7, 4.45, 5.2, 5.95, 6.7]:
    line(s, 8.1, yy, 13.33, yy, "dark_line", 0.45)
shape(s, 10.25, 0.75, 2.15, 2.15, "navy2", None, True, shape_type=MSO_SHAPE.OVAL)
label(s, 0.68, 0.58, 2.18, "PROJECT OVERVIEW", "dark_card", "teal", 10.5, "dark_line")
textbox(s, 0.68, 1.42, 8.8, 1.3, "EdgeFusion\nSmart NVR", 36, "white", True, line_spacing=0.95)
textbox(s, 0.72, 2.96, 7.6, 0.55, "端边云协同智能网络录像机", 24, "white", True)
textbox(s, 0.72, 3.66, 8.3, 0.42, "端侧采集压缩  ·  边侧稳定汇聚  ·  云端视觉理解", 15, "teal", True)
textbox(s, 0.72, 4.45, 7.5, 0.72, "项目背景 / 系统角色 / 整体架构 / 核心模块\n完整数据流程 / 协同与异常分支", 13.5, "line", False, line_spacing=1.25)
# 封面端边云管线
for x, w, title, sub, kind in [(8.65,1.15,"端","V821 · H.264","process"),(10.22,1.45,"边","IMX6ULL · NVR","data"),(11.95,1.10,"云","视觉理解","external")]:
    node(s, x, 3.22, w, 1.15, title, sub, kind, 20, 8.5)
arrow(s, 9.80, 3.8, 10.22, 3.8, "teal", 2.2)
arrow(s, 11.67, 3.8, 11.95, 3.8, "teal", 2.2)
textbox(s, 0.72, 6.62, 5.5, 0.3, "项目汇报  |  2026.12", 11, "muted_l")

# 02 背景与目标
s = base_slide("为什么需要端边云协同？", "01  项目背景与目标", "在低成本嵌入式硬件上，同时获得稳定录像、可用预览与视觉智能")
textbox(s, 0.62, 1.58, 5.85, 0.35, "要解决的问题", 16, "navy", True)
card(s, 0.58, 2.02, 5.9, 0.95, "算力与智能不匹配", "IMX6ULL 无 H.264 硬解 VPU，不适合持续高成本视觉推理。", "red")
card(s, 0.58, 3.08, 5.9, 0.95, "视频、预览与 AI 争用资源", "若所有业务都解码/转码，有限 CPU 与内存难以支撑稳定主链路。", "amber")
card(s, 0.58, 4.14, 5.9, 0.95, "识别结果必须形成业务闭环", "云端 JSON 还需落成本地事件、快照与现场报警，而非停留在响应文本。", "purple")
textbox(s, 6.9, 1.58, 5.85, 0.35, "项目目标与设计回应", 16, "navy", True)
card(s, 6.82, 2.02, 5.93, 0.95, "稳定接入与录像", "V821 硬编码；网关复用压缩包 remux 成分段 MP4。", "blue")
card(s, 6.82, 3.08, 5.93, 0.95, "低成本的智能分析", "只对低帧率 JPEG 旁路上云，不让全量视频进入视觉模型。", "teal")
card(s, 6.82, 4.14, 5.93, 0.95, "统一管理与联动", "Web 预览/回放/事件/配置，SQLite 持久化，GPIO 现场联动。", "green")
shape(s, 0.58, 5.46, 12.17, 1.12, "navy", None, True)
textbox(s, 0.82, 5.65, 2.0, 0.25, "核心设计原则", 11, "teal", True)
textbox(s, 2.7, 5.58, 9.55, 0.48, "把合适的计算放在合适的位置：端侧编码、边侧汇聚、云端理解", 17, "white", True, valign=MSO_ANCHOR.MIDDLE)
textbox(s, 2.72, 6.11, 9.4, 0.25, "典型源参数：1080p@15fps / 2 Mbps；抽帧宽度与上云频率均可配置", 10.5, "line")

# 03 角色与边界
s = base_slide("主要角色与系统边界", "01  项目背景与目标", "五类参与者围绕一条视频源流协同；边侧网关是数据与控制的汇聚点，其余四方都只与它直接相连")


def role(x, y, title, body, kind, tag):
    col = "blue" if kind == "process" else ("amber" if kind == "storage" else "purple")
    label(s, x, y-0.36, 1.35, tag, col+"_l", col, 9.5)
    node(s, x, y, 2.55, 0.66, title, "", kind, 13.5)
    shape(s, x, y+0.78, 2.55, 0.76, "white", "line", True)
    shape(s, x, y+0.78, 0.06, 0.76, col, None, False)
    textbox(s, x+0.16, y+0.84, 2.31, 0.66, body, 9.8, "slate", False, line_spacing=1.12)


role(0.58, 1.90, "V821 端侧摄像头", "采集 / ISP / H.264 硬编码\n输出 RTSP 主码流\n不做录像、不做云端检测", "process", "视频生产者")
role(10.20, 1.90, "云端多模态模型", "接收 prompt + JPEG data URL\n返回视觉分析文本\n由网关解析为结构化事件", "external", "智能服务")
role(0.58, 3.92, "浏览器 / 播放器", "浏览器：管理、MJPEG、回放\nVLC / ffmpeg / NVR：RTSP\n经 HTTP / RTSP 消费结果", "external", "用户与客户端")
role(10.20, 3.92, "本地存储与 GPIO", "MP4 / SQLite / JPEG / 配置\nLED 与蜂鸣器输出\n持久化与现场反馈", "storage", "数据与执行器")
label(s, 5.55, 1.54, 1.30, "系统枢纽", "blue_l", "blue", 9.5)
node(s, 4.95, 2.20, 3.45, 2.08, "IMX6ULL 边侧网关", "拉流 · 录像 · 抽帧 · 转发\n事件库 · Web · 配置 · 报警\n项目主体，C 多线程守护进程", "process", 16, 10.5)
shape(s, 4.95, 4.55, 3.45, 0.89, "white", "line", True)
textbox(s, 5.13, 4.63, 3.10, 0.26, "职责与边界", 12, "navy", True)
textbox(s, 5.13, 4.91, 3.10, 0.48, "唯一同时连接另外四方的一环：数据在这里汇聚、落盘、分发，控制命令也从这里下发。", 9.8, "slate", False, line_spacing=1.12)
# 四条连线都只连“角色 ↔ 网关”；双箭头的两条表示请求与响应各走一个方向
elbow(s, [(3.13, 2.23), (3.95, 2.23), (3.95, 2.75), (4.95, 2.75)], "teal", 1.8)
textbox(s, 3.22, 1.95, 1.65, 0.24, "RTSP · H.264 压缩流", 9, "slate")
line(s, 8.40, 2.75, 9.40, 2.75, "teal", 1.8); line(s, 9.40, 2.75, 9.40, 2.23, "teal", 1.8)
arrow(s, 9.40, 2.23, 10.20, 2.23, "teal", 1.8); arrow(s, 8.80, 2.75, 8.40, 2.75, "teal", 1.8)
textbox(s, 8.50, 1.68, 1.62, 0.48, "HTTPS 请求 / 响应\nJPEG 上行 · 文本下行", 9, "slate")
elbow(s, [(3.13, 4.25), (3.95, 4.25), (3.95, 3.73), (4.95, 3.73)], "teal", 1.8)
arrow(s, 3.70, 4.25, 3.13, 4.25, "teal", 1.8)
textbox(s, 3.22, 4.33, 1.65, 0.48, "HTTP / RTSP 请求\nMJPEG · MP4 · JSON 响应", 9, "slate")
elbow(s, [(8.40, 3.73), (9.40, 3.73), (9.40, 4.25), (10.20, 4.25)], "teal", 1.8)
textbox(s, 8.50, 4.33, 1.62, 0.56, "MP4 / SQLite / JPEG 落盘\nGPIO：LED · 蜂鸣器", 9, "slate")
shape(s, 0.58, 5.55, 12.17, 1.08, "white", "line", True)
textbox(s, 0.80, 5.73, 2.00, 0.30, "数据所有权边界", 12, "navy", True)
textbox(s, 2.58, 5.66, 9.78, 0.64, "端侧只负责产生压缩流；边侧负责持久化与分发；云端只返回分析结果。\n浏览器与播放器不直接访问板端文件系统，而是经 Web / RTSP 接口读取。", 12, "slate", False, line_spacing=1.14)

# 04 总体架构与数据流总图
s = base_slide("端到端整体架构与数据流总图", "02  整体架构", "主方向从左到右；同一个 AVPacket 在边侧被拉流线程依次借给录像、抽帧、转发三路", dark=True)
# A 录像链（顶行）
node(s, 0.55, 1.60, 1.15, 0.82, "GC2083", "MIPI CSI", "external", 12, 9)
node(s, 1.93, 1.60, 1.30, 0.82, "V821", "VI·ISP·VENC", "process", 13, 9)
node(s, 3.78, 1.60, 1.75, 0.82, "stream_receiver", "RTSP 拉流 · 唯一生产者", "process", 12, 9)
node(s, 6.00, 1.60, 1.25, 0.82, "recorder", "remux / 分段", "process", 12, 9)
node(s, 7.60, 1.60, 1.35, 0.82, "MP4 录像段", "storage_dir", "storage", 12, 9)
node(s, 9.30, 1.60, 1.75, 0.82, "Web", "列表 · Range · 事件", "process", 12, 9)
node(s, 11.40, 1.60, 1.50, 0.82, "浏览器", "回放 / 下载 / 事件", "external", 12, 9)
arrow(s, 1.70, 2.01, 1.93, 2.01, "teal", 2)
arrow(s, 3.23, 2.01, 3.78, 2.01, "teal", 2)
textbox(s, 1.75, 2.50, 1.50, 0.22, "H.264 RTSP :8554/ch0", 8.5, "line", False, PP_ALIGN.CENTER)
for a, b in [(5.53, 6.00), (7.25, 7.60), (8.95, 9.30), (11.05, 11.40)]:
    arrow(s, a, 2.01, b, 2.01, "blue", 1.8)
label(s, 5.95, 2.47, 0.80, "A 录像", "blue_l", "blue", 9)
# 三路扇出同色同源：都从 stream_receiver 引出（第三路沿左侧下行，避免穿过 frame_grabber）
arrow(s, 4.65, 2.42, 4.65, 3.16, "blue", 1.7)
elbow(s, [(3.78, 2.30), (3.45, 2.30), (3.45, 5.63), (3.78, 5.63)], "blue", 1.7)
# B 预览链 + C 云 AI 事件链（共用最新 JPEG）
node(s, 3.78, 3.16, 1.75, 0.80, "frame_grabber", "软解 / 缩放 / JPEG", "process", 11.5, 9)
node(s, 5.95, 3.16, 1.40, 0.80, "最新 JPEG", "内存 · 仅 1 张", "data", 12, 9)
node(s, 7.80, 2.56, 1.35, 0.70, "Web MJPEG", "预览 / 抓拍", "process", 11, 9)
node(s, 7.80, 3.76, 1.35, 0.70, "cloud_ai", "周期取帧", "process", 11, 9)
node(s, 9.55, 3.76, 1.35, 0.70, "云端模型", "HTTPS + Base64", "external", 11, 9)
node(s, 11.20, 3.76, 1.70, 0.70, "event_bus", "入库 · 快照 · 通知", "process", 11, 9)
arrow(s, 5.53, 3.56, 5.95, 3.56, "teal", 1.8)
arrow(s, 7.35, 3.42, 7.80, 2.95, "teal", 1.6)
arrow(s, 7.35, 3.70, 7.80, 4.07, "teal", 1.6)
arrow(s, 9.15, 4.11, 9.55, 4.11, "purple", 1.6, None, True, True)
# 发布者是 cloud_ai（ai_thread），不是云端：从 cloud_ai 顶部绕过云端模型指向 event_bus
elbow(s, [(8.475, 3.76), (8.475, 3.50), (12.05, 3.50), (12.05, 3.76)], "blue", 1.6)
textbox(s, 9.40, 3.53, 1.55, 0.20, "非 none 才发布", 8.5, "line", False, PP_ALIGN.CENTER)
label(s, 3.78, 4.00, 0.80, "B 预览", "teal_l", "teal", 9)
label(s, 7.80, 4.52, 0.80, "C 云AI", "blue_l", "blue", 9)
# 事件落盘与报警：event_bus 只回调 alarm，GPIO 由 alarm_thread 驱动
node(s, 9.95, 4.90, 1.45, 0.68, "SQLite + 快照", "events / evt_id.jpg", "storage", 10.5, 8.5)
node(s, 11.55, 4.90, 1.35, 0.68, "alarm", "类型/置信度过滤", "process", 11, 8.5)
node(s, 11.55, 5.74, 1.35, 0.60, "GPIO", "LED / 蜂鸣器", "external", 10.5, 8.5)
arrow(s, 11.70, 4.46, 11.10, 4.90, "amber", 1.4)
arrow(s, 12.22, 4.46, 12.22, 4.90, "blue", 1.5)
arrow(s, 12.22, 5.58, 12.22, 5.74, "red", 1.6)
# E 转发链
node(s, 3.78, 5.22, 1.75, 0.82, "rtsp_server", "NALU → RTP", "process", 11.5, 9)
node(s, 5.70, 5.22, 1.50, 0.82, "PLAY 客户端", "TCP interleaved / UDP", "external", 11.5, 8)
arrow(s, 5.53, 5.63, 5.70, 5.63, "blue", 1.8)
label(s, 3.78, 6.10, 0.80, "E 转发", "blue_l", "blue", 9)
# D 控制链
node(s, 7.38, 5.22, 1.40, 0.82, "Web / conf", "校验·保存·热更新", "dark", 11.5, 8.5)
arrow(s, 8.78, 5.63, 9.08, 5.63, "teal", 1.5, MSO_LINE_DASH_STYLE.DASH)
textbox(s, 9.12, 5.40, 0.78, 0.50, "热更新\nAI·报警\n抽帧·分段", 8.5, "line")
textbox(s, 6.40, 6.10, 3.40, 0.22, "D 控制：浏览器 POST /api/config（虚线下发）", 9, "line", False, PP_ALIGN.CENTER)
# 图例
shape(s, 0.55, 6.48, 12.40, 0.38, "dark_card", "dark_line", True)
textbox(s, 0.72, 6.53, 12.05, 0.24, "图例  ■ 蓝=处理模块   ■ 青=关键数据   ■ 黄=持久化存储   ■ 紫=外部系统/接口   ■ 深=控制面   → 实线=业务数据   ⇢ 虚线=配置控制   红色=报警", 9.3, "line", False, valign=MSO_ANCHOR.MIDDLE)

# 05 功能协同地图
s = base_slide("核心功能如何协同", "02  整体架构", "五条链共享同一进程：录像、预览、云 AI 事件、Web 配置、RTSP 转发；数据面与控制面职责清晰")
chains = [
    ("A", "录像链", "每个视频 AVPacket", "recorder：等关键帧 → remux → 分段 → 清理", "MP4 → Web 列表 / Range 回放", "blue"),
    ("B", "预览链", "旁路视频包（按帧率节流）", "frame_grabber：软解 → 缩放 → 最新 JPEG", "Web MJPEG / 抓拍", "teal"),
    ("C", "云 AI 事件链", "AI 线程周期取最新 JPEG", "cloud_ai 识别 → event_bus 入库 + 快照 + 订阅", "SQLite / 快照；alarm → GPIO", "purple"),
    ("D", "Web 与配置链", "浏览器 HTTP 请求", "web：路由与聚合；conf：校验、原子保存、热更新", "状态 JSON / 文件 / 运行参数下发", "amber"),
    ("E", "转发链", "每个视频包（第三路）", "rtsp_server：切 NALU → RTP 单包 / FU-A", "VLC / ffmpeg / NVR", "blue"),
]
for i,(code,name,trig,proc,out,accent) in enumerate(chains):
    y=1.58+i*0.94
    shape(s,0.58,y,12.17,0.82,"white","line",True)
    label(s,0.75,y+0.26,0.52,code,accent+"_l",accent,11)
    textbox(s,1.42,y+0.12,1.40,0.30,name,13,"navy",True)
    textbox(s,1.42,y+0.46,1.40,0.22,"业务链",9,"muted")
    textbox(s,2.95,y+0.10,2.05,0.62,trig,10.5,"ink",True,valign=MSO_ANCHOR.MIDDLE)
    arrow(s,5.02,y+0.41,5.35,y+0.41,accent,1.6)
    textbox(s,5.50,y+0.10,3.75,0.62,proc,10.5,"ink",False,valign=MSO_ANCHOR.MIDDLE)
    arrow(s,9.32,y+0.41,9.62,y+0.41,accent,1.6)
    textbox(s,9.77,y+0.10,2.70,0.62,out,10.5,"ink",True,valign=MSO_ANCHOR.MIDDLE)
shape(s,0.58,6.27,12.17,0.47,"navy",None,True)
textbox(s,0.8,6.34,11.7,0.26,"协同关键：源流只拉一次｜录像与转发不转码｜JPEG 只保留最新一张｜事件通过订阅联动｜配置集中下发",11.5,"white",True,PP_ALIGN.CENTER)

# 06 V821 端侧
s = base_slide("模块 1｜V821 端侧视频源", "03  核心模块拆解", "触发：sample_rtsp 启动并加载配置｜职责：持续产生标准 H.264 RTSP 流")
steps=[(0.58,"GC2083 摄像头","MIPI CSI 图像","external"),(2.65,"VI 采集","创建 Vipp / VirChn","process"),(4.72,"ISP 处理","图像信号处理","process"),(6.79,"VENC 硬编码","码率控制 / H.264","process"),(8.86,"RTSP Server","Wi-Fi 对外推流","process"),(10.93,"边侧网关","rtsp://…:8554/ch0","external")]
for i,(x,t,sub,k) in enumerate(steps):
    node(s,x,2.15,1.75,1.12,t,sub,k,13,9.5)
    if i<len(steps)-1: arrow(s,x+1.77,2.71,x+2.01,2.71,"teal",1.8)
shape(s,0.58,3.72,7.6,1.55,"white","line",True)
textbox(s,0.8,3.93,2.0,0.3,"典型运行配置",13,"navy",True)
bullet_list(s,0.8,4.32,6.95,["主码流：1920×1080 @ 15fps，2 Mbps（README 典型配置）","只推主码流 ch0；子码流关闭；main_file_path 留空（注释掉），不在端侧录像"],11.2,row_h=0.42)
card(s,8.42,3.72,4.33,1.55,"工程边界","端侧保持轻量：不集中管理录像、不做云端视觉理解。\n网关负责后续持久化、分发与智能闭环。","teal",body_size=11.2)
meta_strip(s,[("触发","端侧 sample 启动"),("输入","MIPI CSI 原始图像"),("输出","H.264 RTSP 主码流"),("存储","端侧不写录像文件"),("下游","stream_receiver 拉流")])

# 07 stream_receiver
s = base_slide("模块 2｜RTSP 拉流与三路扇出", "03  核心模块拆解", "stream_receiver 是全链路唯一数据包生产者；每个视频 AVPacket 依次只读借给三路，返回后由拉流线程统一释放")
# 第一行：连接与取包
row1 = [(0.58,"启动拉流线程","main → stream_receiver_start","process"),(3.70,"open_input","打开 RTSP · 找视频流","process"),
        (6.82,"初始化下游","recorder / frame_grabber /\nrtsp_server（首次连上后）","process"),(9.94,"av_read_frame","取到一个 AVPacket","data")]
for x,t,sub,k in row1:
    node(s,x,1.62,2.40,0.80,t,sub,k,13,9.5)
for x in [2.98,6.10,9.22]: arrow(s,x,2.02,x+0.72,2.02,"blue",1.8)
# 第二行：同一个包依次借给三路，再统一释放
row2 = [(0.58,1.95,"recorder_write_packet","录像主线：clone → MP4",10.5),(2.95,1.95,"frame_grabber_feed","旁路：软解 → JPEG",11),
        (5.32,2.15,"rtsp_server_on_packet","转发：NALU → RTP",11),(7.95,2.30,"av_packet_unref","三路都返回后，拉流线程释放",11)]
for x,w,t,sub,ts in row2:
    node(s,x,3.00,w,0.80,t,sub,"process",ts,9)
for a,b in [(2.53,2.95),(4.90,5.32),(7.47,7.95),(10.25,10.95)]: arrow(s,a,3.40,b,3.40,"blue",1.7)
decision(s,10.95,2.93,1.55,0.94,"g_running\n仍为真？",9.5)
elbow(s,[(11.14,2.42),(11.14,2.62),(1.555,2.62),(1.555,3.00)],"teal",1.8)
textbox(s,3.00,2.43,4.60,0.17,"取到视频包（stream_index == 视频流下标）",8.5,"slate")
textbox(s,7.70,2.43,3.35,0.17,"非视频包：直接 av_packet_unref",8.5,"slate")
elbow(s,[(12.225,2.93),(12.225,2.78),(12.64,2.78),(12.64,2.02),(12.34,2.02)],"teal",1.8)
textbox(s,11.30,2.49,1.30,0.20,"是：继续取包",8.5,"teal",True)
arrow(s,12.225,3.87,12.225,4.22,"slate",1.4)
textbox(s,10.70,4.26,2.05,0.20,"否：收到退出信号，线程返回",8.5,"slate",False,PP_ALIGN.CENTER)
textbox(s,2.95,2.81,4.60,0.17,"依次借用同一个 AVPacket：只读、不接管所有权",8.5,"slate")
# 异常分支
card(s,0.58,4.62,5.97,1.23,"异常与重连","• open_input 失败：等 rtsp_reconnect_s（默认 3 秒）后重试\n• 读包失败 / 录像连续写失败 > 20 次：关闭输入 → 等待 → 重连","red",body_size=10.8)
card(s,6.78,4.62,5.97,1.23,"降级而非全部中断","• frame_grabber 初始化失败：预览 / 上云不可用，重连时再试\n• rtsp_server 初始化失败：转发不可用，录像继续\n• recorder 创建失败：拉流线程退出，进程不会自愈","amber",body_size=10.8)
meta_strip(s,[("触发","main 创建拉流线程"),("输入","V821 H.264 AVPacket"),("输出","同一包的三路只读分发"),("存储","自身不持久化；持有状态"),("下游","recorder / JPEG / RTSP")])

# 08 recorder
s = base_slide("模块 3｜H.264 分段录像", "03  核心模块拆解", "recorder 只重封装，不解码不转码；首段与切段都从关键帧开始，被丢弃的包不会再往下走")
node(s,0.58,1.80,1.15,0.80,"视频 AVPacket","is_key + ts(秒)","data",11,8.5)
decision(s,2.02,1.65,1.45,1.10,"在等\n关键帧？",9.5)
decision(s,3.76,1.65,1.45,1.10,"本包是\n关键帧？",9.5)
node(s,5.50,1.80,1.35,0.80,"开新段","仅此刻发生\n复制 codecpar","process",11.5,8.5)
decision(s,7.14,1.65,1.75,1.10,"段到期\n且关键帧？",9.5)
node(s,9.18,1.80,1.75,0.80,"写头 → 写包","Header 每段一次\nclone · rescale_ts","process",11.5,8.5)
node(s,11.12,1.80,1.63,0.80,"fragmented MP4","rec_时间_序号.mp4\nstorage_dir","storage",10.5,8.5)
arrow(s,1.73,2.20,2.02,2.20,"blue",1.7)
arrow(s,3.47,2.20,3.76,2.20,"blue",1.7); textbox(s,3.47,1.97,0.29,0.20,"是",9,"blue",True,PP_ALIGN.CENTER)
arrow(s,5.21,2.20,5.50,2.20,"blue",1.7); textbox(s,5.21,1.97,0.29,0.20,"是",9,"blue",True,PP_ALIGN.CENTER)
arrow(s,6.85,2.20,7.14,2.20,"blue",1.7)
arrow(s,8.89,2.20,9.18,2.20,"blue",1.7); textbox(s,8.86,1.97,0.36,0.20,"否",9,"blue",True,PP_ALIGN.CENTER)
arrow(s,10.93,2.20,11.12,2.20,"blue",1.7)
# “不在等关键帧”的包绕过前两个判断，直接进入切段判断
elbow(s,[(2.745,1.65),(2.745,1.50),(8.015,1.50),(8.015,1.65)],"blue",1.5)
textbox(s,4.95,1.27,3.60,0.20,"否：不在等关键帧，直接进入切段判断",8.5,"blue",False,PP_ALIGN.CENTER)
# 丢弃分支到此结束；切段分支关旧段、清磁盘、开新段后回到写头
node(s,3.76,3.15,1.45,0.72,"丢弃本包","返回 0，本包结束","danger",11,8.5)
arrow(s,4.485,2.75,4.485,3.15,"red",1.5); textbox(s,4.56,2.84,0.40,0.20,"否",9,"red",True)
node(s,7.14,3.15,1.75,0.72,"关旧段 → 开新段","trailer → cleanup_disk","process",10.5,8.5)
arrow(s,8.015,2.75,8.015,3.15,"amber",1.5); textbox(s,8.08,2.84,0.40,0.20,"是",9,"amber",True)
elbow(s,[(8.89,3.51),(10.055,3.51),(10.055,2.60)],"blue",1.5)
textbox(s,2.02,2.82,1.45,0.20,"waiting_key = 1",8.5,"muted",False,PP_ALIGN.CENTER)
textbox(s,5.25,2.82,2.70,0.20,"到期 = 已写头 + 关键帧 + 时长达标",8.5,"muted",False,PP_ALIGN.CENTER)
# 设计与清理
card(s,0.58,4.12,3.7,1.35,"为什么这样做","remux 降低 CPU 开销；关键帧起段保证可解码；fMP4 降低对最终 trailer 的依赖，提高中断后的可恢复性。","blue",body_size=10.6)
card(s,4.5,4.12,3.7,1.35,"容量不足分支","创建录像器与切段后检查剩余空间；低于阈值时按文件名从旧到新删除 .mp4，跳过当前段。","amber",body_size=10.6)
card(s,8.42,4.12,4.33,1.35,"数据交付","写成功后更新当前段与统计状态；Web 扫描目录生成列表，并通过 HTTP Range 读取文件。","teal",body_size=10.6)
meta_strip(s,[("触发","每个视频 AVPacket"),("输入","压缩包 / is_key / ts(秒)"),("输出","可分段回放的 MP4"),("存储","storage_dir；旧段循环清理"),("下游","Web 列表 / 回放 / 下载")])

# 09 frame_grabber
s = base_slide("模块 4｜JPEG 抽帧与共享最新帧", "03  核心模块拆解", "frame_grabber 是旁路：解码失败不影响录像与转发；Web 和云 AI 共用一份内存缓存")
node(s,0.58,1.75,1.45,1.0,"AVPacket","拉流线程串行喂入","data",11.5,9)
node(s,2.30,1.75,1.40,1.0,"H.264 软解码","avcodec","process",11.5,9)
decision(s,4.04,1.62,1.70,1.25,"距上次产出\n满间隔？",9.5)
node(s,6.00,1.75,1.48,1.0,"等比缩放","swscale→YUVJ420P","process",11.5,9)
node(s,7.72,1.75,1.42,1.0,"MJPEG 编码","质量可配置","process",11.5,9)
node(s,9.44,1.75,1.60,1.0,"加锁覆盖缓存","仅最新 1 张 JPEG","data",11.5,9)
arrow(s,2.03,2.25,2.30,2.25,"teal",1.7)
arrow(s,3.70,2.25,4.04,2.25,"teal",1.7)
arrow(s,5.74,2.25,6.00,2.25,"teal",1.7); textbox(s,5.68,2.00,0.36,0.20,"是",9,"teal",True,PP_ALIGN.CENTER)
arrow(s,7.48,2.25,7.72,2.25,"teal",1.7)
arrow(s,9.14,2.25,9.44,2.25,"teal",1.7)
# 节流：间隔内的帧直接丢掉，不做缩放和编码
node(s,4.04,3.20,1.70,0.48,"丢弃本帧","不做缩放和编码","danger",10.5,8.5)
arrow(s,4.89,2.87,4.89,3.20,"red",1.4); textbox(s,4.96,2.92,0.40,0.20,"否",9,"red",True)
# 两个消费者都拿 malloc 独立拷贝
node(s,11.55,1.50,1.20,0.80,"cloud_ai","周期取拷贝","process",11,9)
node(s,11.55,2.45,1.20,0.80,"Web","MJPEG / 抓拍","process",11,9)
arrow(s,11.04,2.10,11.49,1.95,"blue",1.6)
arrow(s,11.04,2.40,11.49,2.80,"blue",1.6)
textbox(s,9.10,3.28,3.65,0.24,"get_jpeg → malloc 独立拷贝 → 调用方 free",9.5,"slate",False,PP_ALIGN.CENTER)
textbox(s,6.06,2.90,5.00,0.22,"解码 / 缩放 / 编码都在拉流线程上执行：失败只少一帧，耗时却记在主链路线程上",8.5,"slate")
card(s,0.58,3.78,4.0,1.58,"为什么只留最新一张","预览与 AI 都更关心“当前画面”而非历史队列；避免帧队列占用内存。互斥锁保护缓存，消费者拿到独立拷贝，避免读写半张图。","teal",body_size=11)
card(s,4.82,3.78,3.70,1.58,"异常与降级","坏包、送包失败、取帧失败或 JPEG 编码失败：跳过当前包/帧，始终不阻断录像主链路。缓存分配失败时保留旧帧。","red",body_size=11)
card(s,8.76,3.78,3.99,1.58,"配置入口","产出帧率上限由 web_mjpeg_fps 热更新；输出宽度（ai_frame_width）与 JPEG 质量在建旁路时读取。","amber",body_size=10.8)
meta_strip(s,[("触发","每个视频 AVPacket"),("输入","H.264 压缩包 + 抽帧配置"),("输出","JPEG 最新缓存 / 独立拷贝"),("存储","内存，不直接写磁盘"),("下游","Web MJPEG / 抓拍 / cloud_ai")])

# 10 cloud_ai
s = base_slide("模块 5｜云端视觉分析", "03  核心模块拆解", "cloud_ai 周期消费最新 JPEG；网络或解析失败只放弃当前帧，本地录像继续")
node(s,0.58,1.63,1.25,0.88,"AI 线程周期","间隔 1s/ai_fps","process",11.5,9)
decision(s,2.05,1.42,1.95,1.30,"AI 已启用？\nai_enable 且\n有 token",9.5)
node(s,4.20,1.63,1.40,0.88,"读取最新 JPEG","get_jpeg 拷贝","data",11.5,9)
node(s,5.85,1.63,1.45,0.88,"构造请求","Base64 data URL + prompt","process",11,9)
node(s,7.65,1.63,1.45,0.88,"HTTPS POST","chat/completions","external",11.5,9)
node(s,9.45,1.63,1.45,0.88,"解析模型响应","content → JSON → event_t","process",11,9)
decision(s,11.05,1.42,1.70,1.30,"event_type\n= none？",9.5)
arrow(s,1.83,2.07,2.05,2.07,"blue",1.6)
arrow(s,4.00,2.07,4.20,2.07,"blue",1.6); textbox(s,3.96,1.80,0.28,0.20,"是",9,"blue",True,PP_ALIGN.CENTER)
for a,b in [(5.50,5.85),(7.30,7.65),(9.10,9.45),(10.90,11.05)]: arrow(s,a,2.07,b,2.07,"blue",1.6)
node(s,2.30,3.10,1.45,0.75,"纯本地模式","线程返回，不调用云","neutral",11,9)
arrow(s,3.025,2.72,3.025,3.10,"slate",1.4); textbox(s,3.09,2.80,0.40,0.20,"否",9,"slate",True)
# 失败分支：从构造请求到解析响应，任一步失败都只放弃本帧
node(s,6.20,3.10,2.45,0.70,"失败：记日志，放弃本帧","传输失败 / 非 200 / 缺 content / JSON 非法","danger",10.5,8.5)
for x in [6.575,8.375,9.58]: line(s,x,2.51,x,2.95,"red",1.3,MSO_LINE_DASH_STYLE.DASH)
line(s,6.575,2.95,9.58,2.95,"red",1.3,MSO_LINE_DASH_STYLE.DASH)
arrow(s,7.425,2.95,7.425,3.10,"red",1.3,MSO_LINE_DASH_STYLE.DASH)
# none 过滤
node(s,8.95,3.25,1.45,0.72,"不发布事件","避免刷库","neutral",11,9)
node(s,10.95,3.25,1.80,0.72,"event_bus_publish","event_t + 同一帧 JPEG","data",11,9)
line(s,11.90,2.72,11.90,2.84,"teal",1.5)
elbow(s,[(11.90,2.84),(9.675,2.84),(9.675,3.25)],"teal",1.5)
arrow(s,11.90,2.84,11.90,3.25,"teal",1.5)
textbox(s,10.40,2.63,0.40,0.20,"是",9,"teal",True,PP_ALIGN.CENTER)
textbox(s,11.96,2.63,0.40,0.20,"否",9,"teal",True,PP_ALIGN.CENTER)
# 三个出口都回到线程周期，等待下一轮
line(s,7.425,3.80,7.425,4.05,"slate",1.4); line(s,7.425,4.05,1.205,4.05,"slate",1.4)
arrow(s,1.205,4.05,1.205,2.51,"slate",1.4)
line(s,9.675,3.97,9.675,4.05,"slate",1.4); line(s,11.85,3.97,11.85,4.05,"slate",1.4)
line(s,7.425,4.05,11.85,4.05,"slate",1.4)
textbox(s,1.60,4.08,6.40,0.20,"等待一个间隔（1 秒 / ai_fps，启动时算一次）后进入下一轮",8.5,"slate")
card(s,0.58,4.36,5.82,1.12,"关键数据实体","event_type / confidence / description / suggested_action → event_t；触发帧随事件一起交给 event_bus。","teal",body_size=10.8)
card(s,6.64,4.36,6.11,1.12,"异常与超时分支","传输失败、HTTP 非 200、响应缺 content、JSON 缺失或不合法 → 记日志并结束本轮；HTTP 超时 ai_http_timeout_s 可配置（默认 30 秒）。","red",body_size=10.8)
meta_strip(s,[("触发","AI 线程周期取帧"),("输入","JPEG + prompt + 模型配置"),("输出","非 none 的结构化事件"),("存储","本模块不持久化"),("下游","event_bus_publish")])

# 11 event_bus + alarm
s = base_slide("模块 6｜事件中枢与 GPIO 报警", "03  核心模块拆解", "event_bus 先持久化再通知；alarm 回调只登记请求，延时 GPIO 动作交给独立线程")
# 主流水线：前四步持锁，回调在放锁之后
node(s,0.58,1.58,1.25,0.82,"发布事件","event_t + JPEG","data",11.5,9)
node(s,2.10,1.58,1.45,0.82,"INSERT events","回填 id / created_at","process",11.5,9)
node(s,3.85,1.58,1.45,0.82,"保存触发帧","evt_<id>.jpg","storage",11.5,9)
node(s,5.60,1.58,1.40,0.82,"UPDATE 路径","jpeg_path 回填","process",11.5,9)
node(s,7.30,1.58,1.85,0.82,"通知订阅者","同步回调 alarm.on_event","process",11.5,9)
decision(s,9.40,1.37,1.75,1.25,"类型且\n置信度\n达标？",9.5)
node(s,11.35,1.58,1.40,0.82,"alarm_thread","GPIO 高→延时→低","process",11,8.5)
for a,b in [(1.83,2.10),(3.55,3.85),(5.30,5.60),(7.00,7.30),(9.15,9.40)]: arrow(s,a,1.99,b,1.99,"blue",1.55)
arrow(s,11.15,1.995,11.35,1.995,"red",1.6)
textbox(s,11.13,1.70,0.24,0.20,"是",9,"red",True,PP_ALIGN.CENTER)
textbox(s,1.95,2.50,7.20,0.20,"前四步持 g_lock 完成：入库、快照落盘、回填、清理旧快照期间，查询会被挡住",8.5,"slate")
textbox(s,11.00,2.46,1.75,0.36,"g_pending = 持续秒数\n条件变量唤醒线程",8.5,"slate",False,PP_ALIGN.CENTER)
# 存储实体与查询
node(s,2.10,3.00,1.45,0.72,"SQLite events","sqlite_db_path","storage",11,8.5)
node(s,3.85,3.00,1.45,0.72,"事件快照目录","storage_dir\n../snapshots","storage",10.5,8)
arrow(s,2.825,2.40,2.825,3.00,"amber",1.3)
arrow(s,4.575,2.40,4.575,3.00,"amber",1.3)
node(s,6.10,3.00,2.30,0.72,"Web 事件查询","分页 / 类型 / 详情","process",11,9)
arrow(s,5.30,3.36,6.10,3.36,"blue",1.4)
elbow(s,[(2.825,3.72),(2.825,3.90),(6.35,3.90),(6.35,3.72)],"blue",1.4)
# 不过滤通过的分支：事件已入库，只是不报警
node(s,9.40,2.95,1.75,0.55,"不报警","事件已入库，Web 可查","neutral",10.5,8.5)
arrow(s,10.275,2.62,10.275,2.95,"slate",1.4); textbox(s,10.35,2.66,0.40,0.20,"否",9,"slate",True)
card(s,0.58,4.08,3.75,1.35,"入库失败","SQLite 未打开或 INSERT 失败：返回 -1，不通知订阅者，因此本轮不会触发 GPIO。","red",body_size=10.8)
card(s,4.55,4.08,3.75,1.35,"快照失败","事件已经入库；快照未写成功不撤销事件，仍继续通知订阅者。","amber",body_size=10.8)
card(s,8.52,4.08,4.23,1.35,"报警降级与配置","类型或阈值不匹配不报警；GPIO 编号为负禁用该路。报警参数支持热更新，真正输出由 alarm_thread 执行。","purple",body_size=10.6)
meta_strip(s,[("触发","非 none AI 事件发布"),("输入","event_t + 触发 JPEG"),("输出","事件记录 / 快照 / 报警请求"),("存储","SQLite + snapshots 目录"),("下游","Web 查询；LED / 蜂鸣器")])

# 12 RTSP server
s = base_slide("模块 7｜本地 RTSP / RTP 转发", "03  核心模块拆解", "控制面管理会话，媒体面复用原 H.264 包；不解码、不转码、不写盘")
# 控制面
label(s,0.58,1.46,1.05,"控制面","purple_l","purple",10)
node(s,0.58,1.84,1.65,0.82,"RTSP 客户端","VLC / ffmpeg / NVR","external",11.5,9)
node(s,2.70,1.84,2.05,0.82,"OPTIONS / DESCRIBE","SDP：SPS / PPS","process",11,9)
node(s,5.15,1.84,1.85,0.82,"SETUP / PLAY","建立会话并置 playing","process",11,9)
node(s,7.55,1.84,1.80,0.82,"客户端链表","PLAY 状态可接收","data",11.5,9)
for a,b in [(2.23,2.70),(4.75,5.15),(7.00,7.55)]: arrow(s,a,2.25,b,2.25,"purple",1.6)
# 媒体面
label(s,0.58,3.08,1.05,"媒体面","blue_l","blue",10)
node(s,0.58,3.40,1.65,0.82,"源 AVPacket","stream_receiver","data",11.5,9)
node(s,2.70,3.40,2.05,0.82,"切分 NALU","Annex B（avcC 仅建 SDP）","process",11.5,9)
decision(s,5.15,3.18,1.85,1.25,"NALU 超过\n单包载荷？",9.5)
node(s,7.35,2.92,1.55,0.72,"单 NAL RTP","直接封装","process",11,9)
node(s,7.35,4.02,1.55,0.72,"FU-A 分片","拆成多个 RTP","process",11,9)
node(s,9.35,3.40,1.75,0.82,"逐个客户端发送","遍历 playing=1 的会话","process",11,9)
node(s,11.40,3.40,1.35,0.82,"RTSP 客户端","接收 RTP","external",11,9)
arrow(s,2.23,3.81,2.70,3.81,"blue",1.6); arrow(s,4.75,3.81,5.15,3.81,"blue",1.6)
arrow(s,7.00,3.66,7.35,3.32,"blue",1.4); textbox(s,6.96,3.26,0.34,0.20,"否",9,"blue",True,PP_ALIGN.CENTER)
arrow(s,7.00,3.95,7.35,4.32,"blue",1.4); textbox(s,6.98,4.30,0.34,0.20,"是",9,"blue",True,PP_ALIGN.CENTER)
arrow(s,8.90,3.32,9.35,3.60,"blue",1.5); arrow(s,8.90,4.34,9.35,4.02,"blue",1.5)
arrow(s,11.10,3.81,11.40,3.81,"purple",1.6)
# 控制面 → 媒体面：PLAY 之后进入链表的会话，才会被媒体面遍历到
elbow(s,[(8.45,2.66),(8.45,2.84),(10.225,2.84),(10.225,3.40)],"teal",1.5)
textbox(s,8.55,2.64,1.60,0.18,"playing = 1 的会话",8.5,"teal")
card(s,0.58,4.86,12.17,1.02,"会话与异常分支","• GET_PARAMETER：保活应答　• TEARDOWN / 断开：移除会话　• UDP EAGAIN：丢当前包　• 连续发送失败 > 3：停止向该客户端发送\n工程边界：控制连接在监听线程里串行处理（第一个客户端不断开，第二个的请求得不到响应）；TCP 发送在拉流线程同步执行，慢客户端可能反压主链路。","red",body_size=10.3)
meta_strip(s,[("触发","RTSP 信令 + 每个视频包"),("输入","源 AVPacket / codecpar / 时基"),("输出","RTP over TCP 或 UDP"),("存储","无持久化；内存会话链表"),("下游","VLC / ffmpeg / 其他 NVR")])

# 13 Web
s = base_slide("模块 8｜Web 管理、实时预览与回放", "03  核心模块拆解", "自研 HTTP Server：每个连接一个线程，把内存帧、录像文件、事件库、配置和运行状态统一暴露给浏览器")
node(s,0.58,2.70,1.55,0.95,"浏览器请求","GET / POST","external",12,9)
node(s,2.35,2.70,1.65,0.95,"HTTP 路由","handle_client_inner","process",12,9)
arrow(s,2.13,3.175,2.35,3.175,"blue",1.8)
# 路由分支五行：接口 → 读哪里 → 回什么
routes=[
    (1.46,"/stream · /api/snapshot","frame_grabber 最新 JPEG","MJPEG 持续推流（间隔固定 200ms）/ 单张抓拍","data"),
    (2.20,"/api/recordings · /rec/<name>","MP4 录像目录","列表 JSON / Range 206 / 下载","storage"),
    (2.94,"/api/events · /api/event/<id>","SQLite events","分页筛选 / 事件详情 JSON","storage"),
    (3.68,"/snap/evt_<id>.jpg · /api/status","快照文件 + 各模块状态","事件图片 / 聚合状态 JSON","storage"),
    (4.42,"/api/config · 其他 GET","g_cfg 副本 + web_root","配置 JSON（token 掩码）/ POST 保存并热更新 / SPA","process"),
]
for yy,path,src,out,k in routes:
    node(s,4.30,yy,2.75,0.60,path,"","process",10.5)
    node(s,7.25,yy,2.05,0.60,src,"",k,10.5)
    node(s,9.50,yy,3.25,0.60,out,"","external",10.5)
    arrow(s,4.00,3.175,4.30,yy+0.30,"blue",1.3)
    arrow(s,7.00,yy+0.30,7.25,yy+0.30,"blue",1.4)
    arrow(s,9.30,yy+0.30,9.50,yy+0.30,"blue",1.4)
shape(s,0.58,5.12,12.17,0.46,"navy",None,True)
textbox(s,0.8,5.19,11.7,0.26,"典型边界：无最新帧抓拍 → 503 ｜ 录像文件不存在 → 404 ｜ 路径含 .. → 403 ｜ Range 越界不回 416，而是收窄到文件范围",10.5,"white",True,PP_ALIGN.CENTER)
meta_strip(s,[("触发","浏览器 HTTP 请求"),("输入","URL / Header / Body / 模块状态"),("输出","HTML / JSON / MJPEG / MP4 / JPEG"),("存储","读取 MP4、SQLite、快照与配置"),("下游","浏览器 SPA；POST 配置进入 conf")])

# 14 conf + lifecycle
s = base_slide("模块 9｜配置热更新与进程生命周期", "03  核心模块拆解", "配置先校验、再原子落盘、后下发；模块按依赖顺序启动，退出时逆序停止")
# 配置主流程：顺序与 serve_config_post 一致
flow=[(0.58,"POST /api/config","JSON 部分字段","external"),(2.57,"解析 + 全量校验","非法 → 400，不变更","process"),(4.56,"conf_save","tmp → fsync → rename","process"),(6.55,"conf_apply_hot","向运行模块下发","process"),(8.54,"更新 Web 副本","成功 → 200","process")]
for i,(x,t,sub,k) in enumerate(flow):
    node(s,x,1.60,1.72,0.88,t,sub,k,11.5,9)
    if i<len(flow)-1: arrow(s,x+1.74,2.04,x+1.93,2.04,"blue",1.5)
node(s,10.65,1.60,2.10,0.88,"热更新目标","log / alarm / cloud_ai\nframe_grabber / 分段时长","process",11,9)
# 下发发生在 conf_apply_hot 这一步；更新 Web 副本是最后一步
elbow(s,[(7.41,2.48),(7.41,2.62),(11.70,2.62),(11.70,2.48)],"teal",1.5,MSO_LINE_DASH_STYLE.DASH)
textbox(s,8.90,2.64,2.20,0.20,"虚线：把可热更新字段下发给各模块",8.5,"teal",False,PP_ALIGN.CENTER)
card(s,0.58,2.90,5.83,1.38,"热更新边界","立即下发：日志级别、报警参数、AI 主要参数（token 除外）、JPEG 产出帧率、录像分段时长。\n仍需重启：监听地址/端口、存储路径、源流连接等启动期字段；运行中 AI 线程的 ai_fps 间隔不会自动重算。","amber",body_size=10.3)
card(s,6.65,2.90,6.10,1.38,"失败路径","请求体为空或字段不合法 → 400；配置写文件失败 → 500，尚未下发模块。\n保存成功后 conf_apply_hot 无统一返回值；AI 开关翻转时可能等待正在进行的云调用结束。","red",body_size=10.3)
# 生命周期：启动顺序与 main.c 一致，退出反过来
textbox(s,0.62,4.42,2.3,0.28,"进程启动顺序",12,"navy",True)
startup=[("conf_load",0.58,1.35,"data"),("event_bus",2.13,1.45,"process"),("alarm",3.78,1.15,"process"),("stream_receiver",5.13,2.05,"process"),("cloud_ai",7.38,1.30,"process"),("web",8.88,0.95,"process")]
for i,(t,x,w,k) in enumerate(startup):
    node(s,x,4.82,w,0.66,t,"",k,10.5)
    if i<len(startup)-1:
        nx=startup[i+1][1]; arrow(s,x+w+0.05,5.15,nx-0.05,5.15,"teal",1.4)
node(s,10.05,4.82,2.70,0.66,"主线程等待退出信号","SIGINT / SIGTERM","external",10.5,8.5)
arrow(s,9.88,5.15,10.05,5.15,"teal",1.4)
textbox(s,0.62,5.62,12.0,0.26,"退出顺序：web → cloud_ai → stream_receiver → alarm → event_bus",10.2,"slate")
meta_strip(s,[("触发","进程启动 / 退出信号 / 配置 POST"),("输入","配置文件或 JSON 更新"),("输出","原子配置落盘 + 参数下发"),("存储","gateway.conf；配置副本"),("下游","日志 / 报警 / AI / JPEG")])

# 15 数据实体与接口
s = base_slide("关键数据实体、接口与存储去向", "04  数据与接口总览", "把“什么数据、在哪里、给谁用”集中对齐，便于理解模块间依赖")
data=[
    ["数据实体 / 接口","来源与格式","存储位置 / 生命周期","主要消费者","关键说明"],
    ["AVPacket","V821 RTSP / H.264 压缩包","拉流线程内；三路返回后 unref","recorder / frame_grabber / rtsp_server","只读借用；录像内部自行 clone"],
    ["最新 JPEG","软解 + 缩放 + MJPEG 编码","frame_grabber 内存；仅最新 1 张","Web 预览/抓拍、cloud_ai","get_jpeg 返回 malloc 拷贝"],
    ["MP4 录像段","H.264 remux / fragmented MP4","storage_dir；按剩余空间清旧段","Web 列表、Range 回放、下载","关键帧起段；段时长可热更新"],
    ["event_t + 快照","模型 JSON + 触发 JPEG","SQLite events + snapshots/evt_id.jpg","Web 事件页、alarm 订阅","id / created_at / jpeg_path 由中枢回填"],
    ["gateway_conf_t","key=value / POST JSON","配置文件 + main/Web/AI 等配置副本","所有运行模块","校验后 tmp+rename；\n字段分热更新 / 重启"],
]
table(s,0.58,1.52,12.17,3.92,data,[2.0,2.45,2.7,2.45,2.57],font_size=9.5)
# 接口带
interfaces=[("RTSP 输入","rtsp://<V821-IP>:8554/ch0","purple"),("RTSP 输出（默认端口）","rtsp://<网关IP>:8554/track0","purple"),("HTTP","默认 8080：Web / API / Range","blue"),("HTTPS","OpenAI 兼容端点\n…/chat/completions","teal"),("GPIO","sysfs：LED / 蜂鸣器","amber")]
for i,(t,v,co) in enumerate(interfaces):
    x=0.58+i*2.46
    shape(s,x,5.72,2.27,0.82,"white","line",True)
    textbox(s,x+0.12,5.8,2.03,0.25,t,10,co,True,margin=0.0)
    textbox(s,x+0.12,6.08,2.03,0.3,v,9.2,"ink",False,valign=MSO_ANCHOR.MIDDLE)

# 16 结论与边界
s = base_slide("项目价值、故障隔离与当前边界", "05  汇报总结", "以一次拉流支撑多类业务，以旁路和订阅降低耦合，以本地持久化形成完整闭环")
# 三大价值
vals=[(0.58,"低成本智能","端侧硬编码 + 边侧 remux\n仅低帧率 JPEG 上云","blue"),(4.52,"完整业务闭环","视频 → 事件 → 存储\n→ Web 展示 → GPIO 联动","teal"),(8.46,"可维护的模块协同","统一配置 / 明确所有权\n线程分工 / 异常降级","purple")]
for x,t,b,co in vals: card(s,x,1.55,3.7,1.25,t,b,co,title_size=15,body_size=11)
# 故障隔离矩阵
textbox(s,0.62,3.1,5.5,0.3,"典型故障如何影响系统",14,"navy",True)
faults=[
    ["故障点","系统行为","不影响的能力"],
    ["源流断开 / 读包失败","关闭输入，按配置等待后重连","已落盘录像与本地 Web 文件服务"],
    ["JPEG 解码/编码失败","跳过当前包或帧，等待后续帧","录像与 RTSP 转发"],
    ["云调用失败 / JSON 无效","放弃当前帧，下一轮再试","本地录像、预览与转发"],
    ["事件快照写失败","保留已入库事件，继续通知订阅者","事件查询与报警主流程"],
]
table(s,0.58,3.5,7.55,2.35,faults,[1.75,2.95,2.85],font_size=9.2)
# 当前边界与后续
card(s,8.38,3.08,4.37,2.77,"当前边界与后续演进","已实现：单路主码流、录像/回放、MJPEG、RTSP 转发、云 AI、事件与报警、Web 配置。\n\n预留/待扩展：MQTT 当前仅配置项；多路接入、事件去重、退避重试、长期稳定性指标等需后续完善。\n\n本汇报不加入未提供的实测性能或稳定性数字。","amber",body_size=10.3)
shape(s,0.58,6.15,12.17,0.55,"navy",None,True)
textbox(s,0.82,6.25,11.7,0.3,"一句话总结：EdgeFusion 用“端侧压缩、边侧复用、云端理解”把低成本硬件组合成可录像、可查看、可分析、可联动的智能 NVR。",12,"white",True,PP_ALIGN.CENTER)

# 17 改进一：现状薄弱链路（规划，不代表已修复）
s = base_slide("改进一｜断流与录像安全：薄弱点落在 A 录像链", "06  改进方案 · 规划", "范围从 V821 / RTSP 输入到本地 MP4 与 /api/status；Web 回放读取结果，云 AI 不在本次核心改造路径")
label(s, 2.48, 1.46, 5.75, "A 录像主链 · 核心薄弱段：断流收尾 → 重连 → 跨会话续录", "red_l", "red", 9.3)
# 用整条录像链定位问题，而不是把故障误画到 Web 回放或云端。
chain17 = [
    (0.58, 1.35, "V821", "H.264 / RTSP 输入", "external"),
    (2.48, 1.75, "stream_receiver", "拉流 · 重连 · 三路扇出", "process"),
    (4.78, 1.45, "recorder", "remux · 分段", "process"),
    (6.78, 1.45, "MP4 录像段", "fragmented MP4", "storage"),
    (8.78, 1.75, "Web", "回放 · /api/status", "process"),
    (11.08, 1.67, "浏览器", "回放 / 状态展示", "external"),
]
for i, (x, w, title, sub, kind) in enumerate(chain17):
    node(s, x, 1.87, w, 0.78, title, sub, kind, 11.5, 8.5)
    if i < len(chain17)-1:
        nx = chain17[i+1][0]
        arrow(s, x+w+0.06, 2.26, nx-0.06, 2.26, "blue" if i else "teal", 1.7)
# 四个弱点分别锚定到真实数据流节点。
weak17 = [
    (2.30, 1.95, "① 断流只关输入", "旧段未关 · 解码器未清"),
    (4.45, 1.80, "② 重连沿用旧段", "新会话时间戳回退"),
    (6.45, 1.80, "③ DTS 非单调", "写失败 → 再触发重连"),
    (8.48, 2.10, "④ 状态不真实 / 读取竞态", "recording 由旧上下文派生"),
]
for x, w, title, sub in weak17:
    node(s, x, 3.00, w, 0.82, title, sub, "danger", 9.6, 8.2)
for x1, x2 in [(3.355, 3.275), (5.505, 5.35), (7.505, 7.35), (9.655, 9.53)]:
    arrow(s, x1, 2.65, x2, 3.00, "red", 1.25, MSO_LINE_DASH_STYLE.DASH)
shape(s, 0.58, 4.05, 12.17, 0.42, "red_l", "red", True)
textbox(s, 0.76, 4.12, 11.82, 0.25, "历史实测（IMX6ULL + 替代 RTSP 源）：停源 60 秒后，140 秒内 22 轮异常重连、462 次写帧失败；recording 仍为 true，重启进程才恢复。", 10.2, "red", True, PP_ALIGN.CENTER)
card(s, 0.58, 4.65, 3.82, 1.08, "核心必做", "断流关旧段；重连等关键帧开新段；状态机与安全快照；网络/存储错误分离；指标与自动化验证。", "blue", title_size=12.5, body_size=10.1)
card(s, 4.60, 4.65, 3.82, 1.08, "关联恢复 / 扩展", "frame_grabber 清理跨会话解码状态；codecpar 变化时重建录像、JPEG、RTSP；存储异常独立恢复。", "amber", title_size=12.5, body_size=10.1)
card(s, 8.62, 4.65, 4.13, 1.08, "不在核心改造范围", "不改 V821 编码、云端模型和 MP4 Range 回放算法；Web 主要改为读取真实状态与恢复后的新录像段。", "teal", title_size=12.5, body_size=10.1)
meta_strip(s, [("核心链路", "A 录像主链"),("起点", "RTSP 输入 / 拉流线程"),("薄弱段", "断流收尾与跨会话续录"),("关联模块", "JPEG 清态 / RTSP 重建"),("目标产物", "独立新 MP4 + 真实状态")])

# 18 改进一：目标处理模式（目标设计，尚未实现）
s = base_slide("改进一｜目标处理模式：会话隔离、分段续录与状态一致性", "06  改进方案 · 规划", "目标设计，尚未实现：网络恢复只负责建立新会话；录像恢复由关旧段、等关键帧、开新段独立完成")
states18 = [
    (0.58, 2.00, "RECORDING", "正常写当前 MP4 段", "success"),
    (3.03, 2.00, "STREAM_LOST", "断流 / 读失败", "danger"),
    (5.48, 2.00, "RECONNECTING", "只重建 RTSP 会话", "process"),
    (7.93, 2.00, "WAIT_KEYFRAME", "新会话不续旧段", "data"),
    (10.38, 2.37, "RECORDING · 新段", "独立时间戳 / 可回放", "success"),
]
for i, (x, w, title, sub, kind) in enumerate(states18):
    node(s, x, 1.72, w, 0.78, title, sub, kind, 11.2, 8.5)
    if i < len(states18)-1:
        nx = states18[i+1][0]
        arrow(s, x+w+0.05, 2.11, nx-0.05, 2.11, "red" if i == 0 else "blue", 1.65)
for x, w, t in [(2.36, 0.90, "断流 / 读失败"),(4.82, 0.90, "进入重连"),(7.27, 0.90, "连接成功"),(9.69, 1.00, "首个关键帧")]:
    textbox(s, x, 1.48, w, 0.18, t, 8.0, "slate", True, PP_ALIGN.CENTER, margin=0.0)
actions18 = [
    (0.58, 2.00, "正常路径", "每个 AVPacket → remux\n更新当前段与最后写入时间", "green"),
    (3.03, 2.00, "统一断流收尾", "on_stream_lost：关旧段\nclose_segment\nwaiting_key=1\n解码器 flush", "red"),
    (5.48, 2.00, "会话与参数检查", "比较新旧 codecpar\n变化：重建三路下游\n未变：保留可复用资源", "blue"),
    (7.93, 2.00, "关键帧随机接入", "非关键帧丢弃\n首个关键帧开新 MP4\n旧段不再追加", "amber"),
    (10.38, 2.37, "恢复与可观测", "记录重连次数 / 恢复耗时\n发布新段与 RECORDING\n进入稳态回归", "green"),
]
for x, w, title, body, accent in actions18:
    card(s, x, 2.85, w, 1.37, title, body, accent, title_size=11.5, body_size=8.9)
# 存储错误不再沿着 RTSP 重连路径恢复；状态查询也不再直接访问拉流线程对象。
arrow(s, 1.58, 4.22, 1.58, 4.32, "red", 1.4)
textbox(s, 1.70, 4.14, 0.85, 0.16, "写失败", 8.0, "red", True, margin=0.0)
card(s, 0.58, 4.32, 5.90, 1.34, "存储异常：错误分离必做 / 独立恢复扩展", "写失败 → 关闭 / 隔离异常段 → RECORD_ERROR + last_error → 存储巡检与退避重试；恢复后仍从关键帧开新段。", "red", title_size=12.2, body_size=10.2)
card(s, 6.72, 4.32, 6.03, 1.34, "状态一致性：Web 只读安全快照", "拉流线程发布 connected / recording / cur_segment / reconnect_count / recovery_ms / last_error；Web 不再直接解引用 g_ic / g_rec。", "teal", title_size=12.2, body_size=10.2)
meta_strip(s, [("触发", "断流 / 写失败 / 状态查询"),("网络恢复", "关旧段 → 建立新会话"),("录像恢复", "等关键帧 → 开新段"),("状态发布", "加锁或原子快照"),("验收", "新段可解码 + 状态一致")])

# 文档属性与保存
prs.core_properties.title = "EdgeFusion Smart NVR 项目汇报"
prs.core_properties.subject = "项目背景、目标、架构、核心模块、完整数据流与协同逻辑"
prs.core_properties.author = "CodeArts"
prs.core_properties.keywords = "EdgeFusion, NVR, V821, IMX6ULL, RTSP, MP4, JPEG, 云端AI, SQLite"
prs.core_properties.comments = "依据项目 README、PROJECT_INTRO.md 与 edgefusion_gateway/src 真实源码整理；所有流程图均为 PowerPoint 原生可编辑形状。"
OUT_DIR.mkdir(parents=True, exist_ok=True)
prs.save(OUT_FILE)
print(f"saved: {OUT_FILE}")
print(f"slides: {len(prs.slides)}")
