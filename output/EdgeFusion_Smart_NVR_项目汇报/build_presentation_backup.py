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
    "slate": "40566E", "dark_bg": "0B1F33", "dark_card": "12314B", "dark_line": "31506A",
}
FONT = "Microsoft YaHei"
FONT_EN = "Aptos"


def rgb(hexstr):
    return RGBColor.from_string(C.get(hexstr, hexstr).replace("#", ""))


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
            r.font.name = font; r.font.size = Pt(size); r.font.bold = bold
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
            r.font.name = FONT; r.font.size = Pt(size); r.font.bold = bold; r.font.color.rgb = rgb(color)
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
        r.font.name = FONT; r.font.size = Pt(title_size); r.font.bold = True; r.font.color.rgb = rgb(title_color)
    if subtitle:
        p = tf.add_paragraph(); p.text = subtitle; p.alignment = PP_ALIGN.CENTER; p.space_after = Pt(0); p.line_spacing = 1.0
        for r in p.runs:
            r.font.name = FONT; r.font.size = Pt(sub_size); r.font.color.rgb = rgb("muted" if kind != "dark" else "line")
    return s


def decision(slide, x, y, w, h, text, size=11.5):
    s = shape(slide, x, y, w, h, "white", "amber", False, 1.2, MSO_SHAPE.DIAMOND)
    shape_text(s, text, size, "ink", True, margin=0.12)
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
        textbox(slide, 0.58, 7.12, 5.5, 0.2, "EDGEFUSION SMART NVR  ·  项目汇报", 8.5, "muted" if not dark else "dark_line")
        textbox(slide, 12.15, 7.08, 0.55, 0.24, f"{n:02d}", 9.5, "muted" if not dark else "line", True, PP_ALIGN.RIGHT)
        line(slide, 0.58, 7.0, 12.75, 7.0, "line" if not dark else "dark_line", 0.7)
    return slide


def card(slide, x, y, w, h, title, body, accent="blue", dark=False, title_size=14, body_size=11.5):
    s = shape(slide, x, y, w, h, "dark_card" if dark else "white", "dark_line" if dark else "line", True)
    shape(slide, x, y, 0.06, h, accent, None, False)
    textbox(slide, x+0.18, y+0.16, w-0.32, 0.34, title, title_size, "white" if dark else "navy", True)
    textbox(slide, x+0.18, y+0.56, w-0.32, h-0.68, body, body_size, "line" if dark else "muted", False, line_spacing=1.14)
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
                    rr.font.name = FONT; rr.font.size = Pt(font_size if r else font_size+0.5)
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
for x, title, sub, kind in [(8.65,"端","V821 · H.264","process"),(10.42,"边","IMX6ULL · NVR","data"),(12.18,"云","视觉理解","external")]:
    node(s, x, 3.22, 1.05 if x<12 else 0.85, 1.15, title, sub, kind, 20, 8.5)
arrow(s, 9.73, 3.8, 10.35, 3.8, "teal", 2.2)
arrow(s, 11.51, 3.8, 12.12, 3.8, "teal", 2.2)
textbox(s, 0.72, 6.62, 5.5, 0.3, "项目汇报  |  2026.12", 11, "muted")

# 02 背景与目标
s = base_slide("为什么需要端边云协同？", "01  项目背景与目标", "在低成本嵌入式硬件上，同时获得稳定录像、可用预览与视觉智能")
textbox(s, 0.62, 1.58, 5.85, 0.35, "要解决的问题", 16, "navy", True)
card(s, 0.58, 2.02, 5.9, 0.95, "算力与智能不匹配", "IMX6ULL 无 H.264 硬解 VPU，不适合持续高成本视觉推理。", "red")
card(s, 0.58, 3.08, 5.9, 0.95, "视频、预览与 AI 争用资源", "若所有业务都解码/转码，有限 CPU 与内存难以支撑稳定主链路。", "amber")
card(s, 0.58, 4.14, 5.9, 0.95, "识别结果必须形成业务闭环", "云端 JSON 还需落成本地事件、可查询快照与现场报警，而非停留在响应文本。", "purple")
textbox(s, 6.9, 1.58, 5.85, 0.35, "项目目标与设计回应", 16, "navy", True)
card(s, 6.82, 2.02, 5.93, 0.95, "稳定接入与录像", "V821 硬编码；网关复用压缩包 remux 成分段 MP4。", "blue")
card(s, 6.82, 3.08, 5.93, 0.95, "低成本的智能分析", "只对低帧率 JPEG 旁路上云，不让全量视频进入视觉模型。", "teal")
card(s, 6.82, 4.14, 5.93, 0.95, "统一管理与会动", "Web 预览/回放/事件/配置，SQLite 持久化，GPIO 现场联动。", "green")
shape(s, 0.58, 5.46, 12.17, 1.12, "navy", None, True)
textbox(s, 0.82, 5.65, 2.0, 0.25, "核心设计原则", 11, "teal", True)
textbox(s, 2.7, 5.58, 9.55, 0.48, "把合适的计算放在合适的位置：端侧编码、边侧汇聚、云端理解", 17, "white", True, valign=MSO_ANCHOR.MIDDLE)
textbox(s, 2.72, 6.11, 9.4, 0.25, "典型源参数：1080p@15fps / 2 Mbps；抽帧宽度与上云频率均可配置", 10.5, "line")

# 03 角色与边界
s = base_slide("主要角色与系统边界", "01  项目背景与目标", "五类参与者围绕一条视频源流协同；边侧网关是数据与控制的汇聚点")
roles = [
    (0.58, "V821 端侧摄像头", "采集 / ISP / H.264 硬编码\n输出 RTSP 主码流\n不做录像、不做云端检测", "process", "视频生产者"),
    (3.05, "IMX6ULL 边侧网关", "拉流 / 录像 / 抽帧 / 转发\n事件库 / Web / 配置 / 报警\n项目主体，C 多线程守护进程", "data", "系统枢纽"),
    (5.52, "云端多模态模型", "接收 prompt + JPEG data URL\n返回视觉分析文本\n由网关解析为结构化事件", "external", "智能服务"),
    (7.99, "浏览器 / 播放器", "浏览器：管理、MJPEG、回放\nVLC / ffmpeg / NVR：RTSP\n通过 HTTP / RTSP 消费结果", "external", "用户与客户端"),
    (10.46,"本地存储与 GPIO", "MP4 / SQLite / JPEG / 配置\nLED 与蜂鸣器输出\n持久化与现场反馈", "storage", "数据与执行器"),
]
for x,title,body,kind,tag in roles:
    label(s, x+0.18, 1.62, 1.18, tag, "blue_l" if kind in ("process","data") else ("amber_l" if kind=="storage" else "purple_l"), "blue" if kind in ("process","data") else ("amber" if kind=="storage" else "purple"), 9.5)
    node(s, x, 2.05, 2.25, 1.08, title, "", kind, 14)
    card(s, x, 3.28, 2.25, 1.9, "职责与边界", body, "blue" if kind in ("process","data") else ("amber" if kind=="storage" else "purple"), body_size=10.5)
for i in range(4):
    x1 = 2.84+i*2.47; arrow(s, x1, 2.59, x1+0.18, 2.59, "teal", 1.8)
shape(s, 0.58, 5.55, 12.17, 1.08, "white", "line", True)
textbox(s, 0.8, 5.73, 2.0, 0.3, "数据所有权边界", 12, "navy", True)
textbox(s, 2.58, 5.66, 9.78, 0.64, "端侧只负责产生压缩流；边侧负责持久化与分发；云端只返回分析结果。\n浏览器与播放器不直接访问板端文件系统，而是经 Web / RTSP 接口读取。", 12, "muted", False, valign=MSO_ANCHOR.MIDDLE, line_spacing=1.2)

# 04 总体架构与数据流总图
s = base_slide("端到端整体架构与数据流总图", "02  整体架构", "主方向从左到右；同一 AVPacket 在边侧分成录像、JPEG、RTSP 三路", dark=True)
# 顶部端到端主链
node(s, 0.55, 1.62, 1.25, 0.82, "GC2083", "MIPI CSI", "external", 12, 9)
node(s, 2.02, 1.62, 1.35, 0.82, "V821", "VI → ISP → VENC", "process", 13, 9)
node(s, 3.65, 1.55, 1.7, 0.96, "stream_receiver", "RTSP 拉流 / AVPacket", "data", 12.5, 9)
arrow(s, 1.82, 2.03, 1.96, 2.03, "teal", 2)
arrow(s, 3.39, 2.03, 3.58, 2.03, "teal", 2)
textbox(s, 2.0, 2.48, 1.4, 0.22, "H.264 RTSP :8554/ch0", 8.5, "line", False, PP_ALIGN.CENTER)
# 三分支主干：A 横向；B 向下；C 沿左侧总线下行，避免穿过其他节点
arrow(s, 5.38, 2.03, 5.73, 2.03, "blue", 2)
arrow(s, 4.50, 2.53, 4.50, 2.94, "teal", 1.7)
line(s, 3.62, 2.30, 3.47, 2.30, "purple", 1.5)
line(s, 3.47, 2.30, 3.47, 5.83, "purple", 1.5)
arrow(s, 3.47, 5.83, 3.72, 5.83, "purple", 1.7)
# A 录像链
node(s, 5.78, 1.62, 1.25, 0.82, "recorder", "remux / 分段", "process", 12, 9)
node(s, 7.42, 1.62, 1.32, 0.82, "MP4 录像段", "storage_dir", "storage", 12, 9)
node(s, 9.15, 1.62, 1.25, 0.82, "Web", "列表 / Range", "process", 12, 9)
node(s, 10.82, 1.62, 1.55, 0.82, "浏览器", "回放 / 下载", "external", 12, 9)
for a,b in [(7.05,7.36),(8.76,9.09),(10.42,10.76)]: arrow(s,a,2.03,b,2.03,"blue",1.8)
label(s, 5.72, 2.55, 0.65, "A 录像", "blue_l", "blue", 9)
# B JPEG 链
node(s, 3.78, 3.0, 1.55, 0.82, "frame_grabber", "软解 / 缩放 / JPEG", "process", 11.5, 8.5)
node(s, 5.78, 3.0, 1.32, 0.82, "最新 JPEG", "内存 · 仅 1 张", "data", 12, 9)
node(s, 7.52, 2.85, 1.25, 0.72, "Web MJPEG", "预览 / 抓拍", "process", 11, 8.5)
node(s, 7.52, 3.75, 1.25, 0.72, "cloud_ai", "周期取帧", "process", 11, 8.5)
node(s, 9.15, 3.75, 1.32, 0.72, "云端模型", "HTTPS + Base64", "external", 11, 8.5)
node(s, 10.86, 3.75, 1.5, 0.72, "event_bus", "结构化 event_t", "data", 11, 8.5)
arrow(s, 5.36, 3.41, 5.72, 3.41, "teal", 1.8)
arrow(s, 7.12, 3.28, 7.46, 3.21, "teal", 1.6)
arrow(s, 7.12, 3.55, 7.46, 4.05, "teal", 1.6)
arrow(s, 8.79, 4.11, 9.09, 4.11, "purple", 1.6)
arrow(s, 10.49, 4.11, 10.8, 4.11, "purple", 1.6)
label(s, 3.77, 3.88, 0.85, "B 预览/AI", "teal_l", "teal", 9)
# 事件输出
node(s, 10.72, 4.75, 1.28, 0.7, "SQLite + 快照", "events / evt_id.jpg", "storage", 10.5, 8)
node(s, 12.12, 4.75, 0.82, 0.7, "GPIO", "报警", "external", 10.5, 8)
arrow(s, 11.6, 4.49, 11.45, 4.7, "amber", 1.4)
arrow(s, 12.08, 4.46, 12.48, 4.7, "red", 1.4)
# C RTSP 转发链
node(s, 3.78, 5.42, 1.55, 0.82, "rtsp_server", "NALU → RTP", "process", 11.5, 8.5)
node(s, 5.78, 5.42, 1.55, 0.82, "PLAY 客户端", "TCP interleaved / UDP", "external", 11.5, 8.5)
arrow(s, 5.36, 5.83, 5.72, 5.83, "purple", 1.8)
label(s, 3.77, 6.28, 0.85, "C 转发", "purple_l", "purple", 9)
# D 控制链
node(s, 7.72, 5.42, 1.25, 0.82, "Web / conf", "校验 / 保存 / 热更新", "dark", 11.5, 8.5)
node(s, 9.38, 5.42, 1.5, 0.82, "运行中模块", "AI / 报警 / JPEG / 分段", "dark", 11.5, 8.5)
arrow(s, 8.99, 5.83, 9.32, 5.83, "teal", 1.5, MSO_LINE_DASH_STYLE.DASH)
textbox(s, 7.65, 6.29, 3.35, 0.22, "D 控制：POST /api/config（虚线）", 9, "line", False, PP_ALIGN.CENTER)
# 图例
shape(s, 0.55, 6.48, 12.4, 0.38, "dark_card", "dark_line", True)
textbox(s, 0.72, 6.53, 11.95, 0.24, "图例  ■ 蓝=处理模块   ■ 青=关键数据   ■ 黄=持久化存储   ■ 紫=外部系统/接口   → 实线=业务数据   ⇢ 虚线=配置控制   红色=报警/异常", 9.3, "line", False, valign=MSO_ANCHOR.MIDDLE)

# 05 功能协同地图
s = base_slide("核心功能如何协同", "02  整体架构", "四条业务链共享同一进程，但数据面、智能面与控制面职责清晰")
chains = [
    ("A", "录像链", "每个视频 AVPacket", "recorder：等关键帧 → remux → 分段 → 清理", "MP4 → Web 列表 / Range 回放", "blue"),
    ("B", "预览与 AI 链", "旁路视频包 / AI 周期", "frame_grabber：软解 → 缩放 → JPEG 最新缓存", "MJPEG / 抓拍；cloud_ai 消费同一帧源", "teal"),
    ("C", "事件与转发链", "云端非 none 事件 / RTSP PLAY", "event_bus：入库 + 快照 + 订阅；rtsp_server：RTP 扇出", "SQLite / GPIO；VLC / NVR", "purple"),
    ("D", "Web 与配置链", "浏览器 HTTP 请求", "web：路由与聚合；conf：校验、原子保存、热更新", "状态 JSON / 文件 / 运行参数下发", "amber"),
]
for i,(code,name,trig,proc,out,accent) in enumerate(chains):
    y=1.62+i*1.14
    shape(s,0.58,y,12.17,0.96,"white","line",True)
    label(s,0.75,y+0.18,0.52,code,accent+"_l" if accent+"_l" in C else "blue_l",accent,11)
    textbox(s,1.42,y+0.13,1.35,0.3,name,13,"navy",True)
    textbox(s,1.42,y+0.48,1.35,0.24,"业务链",9,"muted")
    textbox(s,2.95,y+0.14,2.05,0.56,trig,11.5,"ink",True,valign=MSO_ANCHOR.MIDDLE)
    arrow(s,5.02,y+0.48,5.35,y+0.48,accent,1.6)
    textbox(s,5.5,y+0.14,3.75,0.56,proc,11.5,"ink",False,valign=MSO_ANCHOR.MIDDLE)
    arrow(s,9.32,y+0.48,9.62,y+0.48,accent,1.6)
    textbox(s,9.77,y+0.14,2.7,0.56,out,11.5,"ink",True,valign=MSO_ANCHOR.MIDDLE)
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
bullet_list(s,0.8,4.32,6.95,["主码流：1920×1080 @ 15fps，2 Mbps（README 典型配置）","只推主码流 ch0；子码流关闭；main_file_path 注释，不在端侧录像"],11.2,row_h=0.42)
card(s,8.42,3.72,4.33,1.55,"工程边界","端侧保持轻量：不集中管理录像、不做云端视觉理解。\n网关负责后续持久化、分发与智能闭环。","teal",body_size=11.2)
meta_strip(s,[("触发","端侧 sample 启动"),("输入","MIPI CSI 原始图像"),("输出","H.264 RTSP 主码流"),("存储","端侧不写录像文件"),("下游","stream_receiver 拉流")])

# 07 stream_receiver
s = base_slide("模块 2｜RTSP 拉流与三路扇出", "03  核心模块拆解", "stream_receiver 是全链路唯一数据包生产者；每个 AVPacket 依次只读借给三路")
node(s,0.58,1.7,1.55,0.86,"启动拉流线程","main → start","external",12,9)
node(s,2.45,1.7,1.55,0.86,"open_input","RTSP / 找视频流","process",12,9)
node(s,4.32,1.7,1.55,0.86,"初始化下游","recorder / JPEG / RTSP","process",12,9)
node(s,6.19,1.7,1.55,0.86,"av_read_frame","视频 AVPacket","data",12,9)
for x in [2.15,4.02,5.89]: arrow(s,x,2.13,x+0.24,2.13,"blue",1.8)
# 扇出总线
line(s,7.78,2.13,8.08,2.13,"teal",2)
line(s,8.08,2.13,8.08,4.78,"teal",2)
outs=[(2.0,"recorder_write_packet","MP4 分段录像","blue"),(3.25,"frame_grabber_feed","最新 JPEG 缓存","teal"),(4.5,"rtsp_server_on_packet","RTP 转发","purple")]
for yy,t,sub,co in outs:
    arrow(s,8.08,yy+0.13,8.46,yy+0.13,co,1.7)
    node(s,8.52,yy-0.28,1.9,0.82,t,sub,"process" if co!="purple" else "external",10.5,8.5)
node(s,10.78,2.76,1.95,1.1,"av_packet_unref","三路返回后统一释放\n包全程由拉流线程拥有","data",12,9)
arrow(s,10.46,2.54,10.72,3.05,"muted",1.2,MSO_LINE_DASH_STYLE.DASH)
# 异常分支
card(s,0.58,3.04,3.62,2.35,"异常与重连","• open_input / av_read_frame 失败\n  关闭当前输入 → 等待 → 重连\n• 录像连续写失败 >20 次\n  放弃当前连接并重连","red",body_size=10.8)
card(s,4.4,3.04,3.2,2.35,"降级而非全部中断","• JPEG 初始化失败：预览/上云不可用，录像继续\n• RTSP 初始化失败：转发不可用，录像继续\n• recorder 创建失败：拉流线程退出","amber",body_size=10.5)
meta_strip(s,[("触发","main 创建拉流线程"),("输入","V821 H.264 AVPacket"),("输出","同一包的三路只读分发"),("存储","自身不持久化；持有状态"),("下游","recorder / JPEG / RTSP")])

# 08 recorder
s = base_slide("模块 3｜H.264 分段录像", "03  核心模块拆解", "recorder 只重封装，不解码不转码；首段与切段都等待关键帧")
node(s,0.58,1.7,1.38,0.78,"视频 AVPacket","is_key + ts","data",11.5,9)
decision(s,2.25,1.52,1.42,1.15,"新段等待中\n且当前非关键帧？",9.5)
node(s,4.12,1.62,1.48,0.9,"丢弃非关键帧","返回 0，不写文件","danger",11.5,9)
node(s,4.12,2.88,1.48,0.9,"按需打开新段","仅关键帧；复制 codecpar","process",11.5,8.5)
decision(s,6.0,1.52,1.52,1.15,"段已写且到期\n当前为关键帧？",9.5)
node(s,8.0,2.88,1.55,0.9,"关闭旧段 → 开新段","trailer + 清理磁盘","process",10.5,8.5)
node(s,8.0,1.62,1.55,0.9,"写 Header（按需）","clone / rescale_ts / 写包","process",10.5,8.5)
node(s,10.1,1.62,2.15,0.9,"fragmented MP4","storage_dir / rec_时间_序号.mp4","storage",12,9)
arrow(s,1.98,2.09,2.18,2.09,"blue",1.7)
arrow(s,3.7,2.09,4.05,2.09,"red",1.5); textbox(s,3.63,1.72,0.4,0.2,"是",9,"red",True)
arrow(s,2.98,2.7,3.95,3.25,"blue",1.5); textbox(s,2.82,2.86,0.4,0.2,"否",9,"blue",True)
arrow(s,5.63,3.20,6.25,2.62,"blue",1.5)
arrow(s,5.63,2.09,5.93,2.09,"blue",1.7)
arrow(s,7.55,2.09,7.93,2.09,"blue",1.7); textbox(s,7.45,1.72,0.65,0.2,"否/继续写",8.5,"blue",True)
arrow(s,6.77,2.7,7.92,3.25,"amber",1.5); textbox(s,6.67,2.88,0.45,0.2,"是",9,"amber",True)
arrow(s,8.78,2.84,8.78,2.57,"blue",1.5)
arrow(s,9.58,2.09,10.03,2.09,"blue",1.7)
# 设计与清理
card(s,0.58,4.12,3.7,1.35,"为什么这样做","remux 降低 CPU 开销；关键帧起段保证可解码；fMP4 降低对最终 trailer 的依赖，提高中断后的可恢复性。","blue",body_size=10.6)
card(s,4.5,4.12,3.7,1.35,"容量不足分支","创建录像器与切段后检查剩余空间；低于阈值时按文件名从旧到新删除 .mp4，跳过当前段。","amber",body_size=10.6)
card(s,8.42,4.12,4.33,1.35,"数据交付","写成功后更新当前段与统计状态；Web 扫描目录生成列表，并通过 HTTP Range 读取文件。","teal",body_size=10.6)
meta_strip(s,[("触发","每个视频 AVPacket"),("输入","压缩包 / is_key / ts(秒)"),("输出","可分段回放的 MP4"),("存储","storage_dir；旧段循环清理"),("下游","Web 列表 / 回放 / 下载")])

# 09 frame_grabber
s = base_slide("模块 4｜JPEG 抽帧与共享最新帧", "03  核心模块拆解", "frame_grabber 是旁路：解码失败不影响录像与转发；Web 和云 AI 共用一份内存缓存")
steps=[(0.58,"AVPacket","拉流线程串行喂入","data"),(2.36,"H.264 软解码","avcodec","process"),(4.14,"帧率节流","CLOCK_MONOTONIC","process"),(5.92,"等比缩放","swscale → YUVJ420P","process"),(7.70,"MJPEG 编码","质量可配置","process"),(9.48,"加锁覆盖缓存","仅最新 1 张 JPEG","data")]
for i,(x,t,sub,k) in enumerate(steps):
    node(s,x,1.75,1.5,1.0,t,sub,k,11.5,8.5)
    if i<len(steps)-1: arrow(s,x+1.52,2.25,x+1.72,2.25,"teal",1.7)
# 消费者
node(s,11.55,1.48,1.2,0.8,"cloud_ai","周期取拷贝","external",11,8.5)
node(s,11.55,2.58,1.2,0.8,"Web","MJPEG / 抓拍","external",11,8.5)
arrow(s,11.0,2.02,11.49,1.9,"purple",1.6)
arrow(s,11.0,2.48,11.49,2.95,"purple",1.6)
textbox(s,9.34,3.55,3.42,0.32,"get_jpeg → malloc 独立拷贝 → 调用方 free",10,"muted",False,PP_ALIGN.CENTER)
card(s,0.58,3.48,4.0,1.78,"为什么只留最新一张","预览与 AI 都更关心“当前画面”而非历史队列；避免帧队列占用内存。互斥锁保护缓存，消费者拿到独立拷贝，避免读写半张图。","teal",body_size=11)
card(s,4.82,3.48,3.7,1.78,"异常与降级","坏包、送包失败、取帧失败或 JPEG 编码失败：跳过当前包/帧，始终不阻断录像主链路。缓存分配失败时保留旧帧。","red",body_size=11)
card(s,8.76,4.05,3.99,1.21,"配置入口","产出帧率上限由 web_mjpeg_fps 热更新；输出宽度与 JPEG 质量在建旁路时读取。","amber",body_size=10.8)
meta_strip(s,[("触发","每个视频 AVPacket"),("输入","H.264 压缩包 + 抽帧配置"),("输出","JPEG 最新缓存 / 独立拷贝"),("存储","内存，不直接写磁盘"),("下游","Web MJPEG / 抓拍 / cloud_ai")])

# 10 cloud_ai
s = base_slide("模块 5｜云端视觉分析", "03  核心模块拆解", "cloud_ai 周期消费最新 JPEG；网络或解析失败只放弃当前帧，本地录像继续")
node(s,0.58,1.63,1.38,0.88,"AI 线程周期","间隔由 ai_fps 决定","external",11.5,8.5)
decision(s,2.22,1.47,1.45,1.2,"ai_enable=1\n且 token 非空？",9.5)
node(s,4.04,1.63,1.35,0.88,"读取最新 JPEG","get_jpeg 拷贝","data",11.5,8.5)
node(s,5.73,1.63,1.52,0.88,"构造请求","Base64 data URL + prompt","process",11.5,8.5)
node(s,7.62,1.63,1.52,0.88,"HTTPS POST","…/chat/completions","external",11.5,8.5)
node(s,9.52,1.63,1.42,0.88,"解析模型响应","content → JSON → event_t","process",11.5,8.5)
decision(s,11.25,1.47,1.38,1.2,"event_type\n= none？",9.5)
for a,b in [(1.98,2.16),(3.7,3.98),(5.41,5.67),(7.27,7.56),(9.16,9.46),(10.96,11.18)]: arrow(s,a,2.07,b,2.07,"blue",1.6)
node(s,2.22,3.08,1.45,0.82,"纯本地模式","线程返回，不调用云","neutral",11,8.5)
arrow(s,2.94,2.71,2.94,3.02,"muted",1.3); textbox(s,3.02,2.77,0.35,0.2,"否",9,"muted",True)
node(s,9.12,3.25,1.5,0.8,"不发布事件","避免刷库","neutral",11,8.5)
node(s,11.05,3.25,1.7,0.8,"event_bus_publish","event_t + 同一帧 JPEG","data",11,8.5)
arrow(s,11.94,2.71,10.67,3.22,"muted",1.3); textbox(s,11.22,2.82,0.35,0.2,"是",9,"muted",True)
arrow(s,11.94,2.71,11.94,3.19,"teal",1.5); textbox(s,12.03,2.81,0.35,0.2,"否",9,"teal",True)
card(s,0.58,4.27,5.82,1.16,"关键数据实体","event_type / confidence / description / suggested_action → event_t；触发帧随事件一起交给 event_bus。","teal",body_size=10.8)
card(s,6.64,4.27,6.11,1.16,"异常与超时分支","传输失败、HTTP 非 200、响应缺 content、JSON 缺失或不合法：记日志并结束本轮，等待下一帧；HTTP 超时可配置。","red",body_size=10.8)
meta_strip(s,[("触发","AI 线程周期取帧"),("输入","JPEG + prompt + 模型配置"),("输出","非 none 的结构化事件"),("存储","本模块不持久化"),("下游","event_bus_publish")])

# 11 event_bus + alarm
s = base_slide("模块 6｜事件中枢与 GPIO 报警", "03  核心模块拆解", "event_bus 先持久化再通知；alarm 回调只登记请求，延时 GPIO 动作交给独立线程")
# 主流水线
node(s,0.58,1.58,1.45,0.82,"发布事件","event_t + JPEG","data",11.5,8.5)
node(s,2.33,1.58,1.45,0.82,"INSERT events","回填 id / created_at","process",11.5,8.5)
node(s,4.08,1.58,1.45,0.82,"保存触发帧","evt_<id>.jpg","storage",11.5,8.5)
node(s,5.83,1.58,1.45,0.82,"UPDATE 路径","jpeg_path 回填","process",11.5,8.5)
node(s,7.58,1.58,1.45,0.82,"通知订阅者","复制名单后放锁回调","process",11.5,8.5)
decision(s,9.42,1.42,1.42,1.15,"类型匹配且\n置信度达标？",9.5)
node(s,11.22,1.58,1.52,0.82,"alarm_thread","GPIO 高 → 延时 → 低","external",11.5,8.5)
for a,b in [(2.05,2.27),(3.8,4.02),(5.55,5.77),(7.3,7.52),(9.05,9.35),(10.87,11.16)]: arrow(s,a,1.99,b,1.99,"blue",1.55)
# 存储实体
node(s,2.25,2.92,1.65,0.8,"SQLite events","sqlite_db_path","storage",11,8.5)
node(s,4.15,2.92,1.65,0.8,"事件快照目录","storage_dir/../snapshots","storage",10.5,8)
node(s,8.03,3.02,1.65,0.8,"Web 事件查询","分页 / 类型 / 详情","external",11,8.5)
arrow(s,3.08,2.43,3.08,2.86,"amber",1.3)
arrow(s,4.85,2.43,4.85,2.86,"amber",1.3)
arrow(s,5.67,3.32,7.97,3.32,"purple",1.3)
# 异常分支
card(s,0.58,4.08,3.75,1.35,"入库失败","SQLite 未打开或 INSERT 失败：返回 -1，不通知订阅者，因此本轮不会触发 GPIO。","red",body_size=10.8)
card(s,4.55,4.08,3.75,1.35,"快照失败","事件已经入库；快照未写成功不撤销事件，仍继续通知订阅者。","amber",body_size=10.8)
card(s,8.52,4.08,4.23,1.35,"报警降级与配置","类型或阈值不匹配不报警；GPIO=-1 禁用该路。报警参数支持热更新，真正输出由 alarm_thread 执行。","purple",body_size=10.6)
meta_strip(s,[("触发","非 none AI 事件发布"),("输入","event_t + 触发 JPEG"),("输出","事件记录 / 快照 / 报警请求"),("存储","SQLite + snapshots 目录"),("下游","Web 查询；LED / 蜂鸣器")])

# 12 RTSP server
s = base_slide("模块 7｜本地 RTSP / RTP 转发", "03  核心模块拆解", "控制面管理会话，媒体面复用原 H.264 包；不解码、不转码、不写盘")
# 控制面
label(s,0.58,1.52,1.05,"控制面", "purple_l","purple",10)
node(s,0.58,1.96,1.72,0.82,"RTSP 客户端","VLC / ffmpeg / NVR","external",11.5,8.5)
node(s,2.75,1.96,2.05,0.82,"OPTIONS / DESCRIBE","SDP：SPS / PPS","process",11,8.5)
node(s,5.25,1.96,1.75,0.82,"SETUP / PLAY","建立会话并置 playing","process",11,8.5)
node(s,7.45,1.96,1.75,0.82,"客户端链表","PLAY 状态可接收","data",11.5,8.5)
for a,b in [(2.32,2.69),(4.82,5.19),(7.02,7.39)]: arrow(s,a,2.37,b,2.37,"purple",1.6)
# 媒体面
label(s,0.58,3.14,1.05,"媒体面", "blue_l","blue",10)
node(s,0.58,3.58,1.72,0.82,"源 AVPacket","stream_receiver","data",11.5,8.5)
node(s,2.75,3.58,1.65,0.82,"切分 NALU","Annex B / AVCC","process",11.5,8.5)
decision(s,4.78,3.42,1.42,1.15,"超过单包\nRTP 载荷？",9.5)
node(s,6.62,3.18,1.48,0.75,"单 NAL RTP","直接封装","process",11,8.5)
node(s,6.62,4.18,1.48,0.75,"FU-A 分片","拆成多个 RTP","process",11,8.5)
node(s,8.55,3.58,1.65,0.82,"逐个 PLAY 客户端","TCP interleaved / UDP","external",11,8.5)
arrow(s,2.32,3.99,2.69,3.99,"blue",1.6); arrow(s,4.42,3.99,4.72,3.99,"blue",1.6)
arrow(s,6.22,3.78,6.56,3.55,"blue",1.4); textbox(s,6.15,3.44,0.35,0.2,"否",9,"blue",True)
arrow(s,6.22,4.2,6.56,4.48,"blue",1.4); textbox(s,6.15,4.42,0.35,0.2,"是",9,"blue",True)
arrow(s,8.12,3.56,8.49,3.88,"blue",1.5); arrow(s,8.12,4.55,8.49,4.12,"blue",1.5)
card(s,10.55,1.62,2.2,3.48,"会话与异常分支","• GET_PARAMETER：保活应答\n• TEARDOWN / 断开：移除会话\n• UDP EAGAIN：当前包丢弃\n• 连续发送失败 >3：停止向该客户端发送\n\n工程边界\nTCP 发送在拉流线程同步执行，慢客户端仍可能反压主链路。","red",body_size=9.7)
meta_strip(s,[("触发","RTSP 信令 + 每个视频包"),("输入","源 AVPacket / codecpar / 时基"),("输出","RTP over TCP 或 UDP"),("存储","无持久化；内存会话链表"),("下游","VLC / ffmpeg / 其他 NVR")])

# 13 Web
s = base_slide("模块 8｜Web 管理、实时预览与回放", "03  核心模块拆解", "自研 HTTP Server 将内存帧、录像文件、事件库和运行状态统一暴露给浏览器")
node(s,0.58,2.38,1.5,0.9,"浏览器请求","GET / POST","external",12,9)
node(s,2.48,2.38,1.6,0.9,"HTTP 路由","handle_client_inner","process",12,9)
arrow(s,2.1,2.83,2.42,2.83,"purple",1.8)
# 路由分支五行
routes=[
    (1.48,"/stream  ·  /api/snapshot","frame_grabber 最新 JPEG","MJPEG 持续推流 / 单张抓拍","teal"),
    (2.38,"/api/recordings  ·  /rec/<name>","MP4 录像目录","列表 JSON / Range 206 / 下载","blue"),
    (3.28,"/api/events  ·  /api/event/<id>","SQLite events","分页筛选 / 事件详情 JSON","purple"),
    (4.18,"/snap/evt_<id>.jpg  ·  /api/status","快照目录 + 各模块状态","事件图片 / 聚合状态 JSON","amber"),
]
for yy,path,src,out,co in routes:
    node(s,4.52,yy,2.75,0.7,path,"","process",10.5)
    node(s,7.68,yy,1.82,0.7,src,"","storage" if "目录" in src or "SQLite" in src else "data",10.5)
    node(s,9.92,yy,2.82,0.7,out,"","external",10.5)
    arrow(s,4.1,2.83,4.46,yy+0.35,co,1.25)
    arrow(s,7.29,yy+0.35,7.62,yy+0.35,co,1.4)
    arrow(s,9.52,yy+0.35,9.86,yy+0.35,co,1.4)
shape(s,0.58,5.22,12.17,0.5,"navy",None,True)
textbox(s,0.8,5.3,11.7,0.26,"典型失败响应：无最新帧抓拍 → 503 ｜ 录像文件不存在 → 404 ｜ 录像路径含 .. → 403 ｜ Range 请求 → 206",10.5,"white",True,PP_ALIGN.CENTER)
meta_strip(s,[("触发","浏览器 HTTP 请求"),("输入","URL / Header / Body / 模块状态"),("输出","HTML / JSON / MJPEG / MP4 / JPEG"),("存储","读取 MP4、SQLite、快照与配置"),("下游","浏览器 SPA；POST 配置进入 conf")])

# 14 conf + lifecycle
s = base_slide("模块 9｜配置热更新与进程生命周期", "03  核心模块拆解", "配置先校验、再原子落盘、后下发；模块按依赖顺序启动，退出时逆序停止")
# 配置主流程
flow=[(0.58,"POST /api/config","JSON 部分字段","external"),(2.57,"解析 + 全量校验","非法 → 400，不变更","process"),(4.56,"conf_save","tmp → fsync → rename","process"),(6.55,"conf_apply_hot","向运行模块下发","process"),(8.54,"更新 Web 配置副本","成功 → 200","data")]
for i,(x,t,sub,k) in enumerate(flow):
    node(s,x,1.6,1.72,0.88,t,sub,k,11.5,8.5)
    if i<len(flow)-1: arrow(s,x+1.74,2.04,x+1.93,2.04,"blue",1.5)
node(s,10.65,1.6,2.1,0.88,"热更新目标","log / alarm / cloud_ai\nframe_grabber / 分段时长","data",11,8.5)
arrow(s,10.28,2.04,10.59,2.04,"teal",1.5,MSO_LINE_DASH_STYLE.DASH)
# 热更新与重启
card(s,0.58,2.86,5.83,1.42,"热更新边界","立即下发：日志级别、报警参数、AI 主要参数、JPEG 产出帧率、录像分段时长。\n仍需重启：监听地址/端口、存储路径、源流连接等启动期字段；运行中 AI 线程的 ai_fps 间隔不会自动重算。","amber",body_size=10.3)
card(s,6.65,2.86,6.1,1.42,"失败路径","请求体为空或字段不合法 → 400；配置写文件失败 → 500，尚未下发模块。\n保存成功后 conf_apply_hot 无统一返回值；AI 开关翻转时可能等待正在进行的云调用结束。","red",body_size=10.3)
# 生命周期
textbox(s,0.62,4.42,2.3,0.28,"进程启动顺序",12,"navy",True)
startup=[("event_bus",0.58),("alarm",2.48),("stream_receiver",4.38),("cloud_ai",6.75),("web",8.65)]
for i,(t,x) in enumerate(startup):
    w=1.6 if t!="stream_receiver" else 2.05
    node(s,x,4.82,w,0.66,t,"","process",10.5)
    if i<len(startup)-1:
        nx=startup[i+1][1]; arrow(s,x+w+0.03,5.15,nx-0.06,5.15,"teal",1.4)
node(s,10.65,4.82,2.1,0.66,"主线程等待退出信号","SIGINT / SIGTERM","external",10.5,8)
arrow(s,10.34,5.15,10.59,5.15,"teal",1.4)
textbox(s,0.62,5.66,9.9,0.26,"退出顺序：web → cloud_ai → stream_receiver → alarm → event_bus",10.2,"muted")
meta_strip(s,[("触发","进程启动 / 退出信号 / 配置 POST"),("输入","配置文件或 JSON 更新"),("输出","原子配置落盘 + 参数下发"),("存储","gateway.conf；各模块配置副本"),("下游","日志 / 报警 / AI / JPEG / 录像")])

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
interfaces=[("RTSP 输入","rtsp://<V821-IP>:8554/ch0","purple"),("RTSP 输出","rtsp://<网关IP>:8554/track0","purple"),("HTTP","默认 8080：Web / API / Range","blue"),("HTTPS","OpenAI 兼容 /chat/completions","teal"),("GPIO","sysfs：LED / 蜂鸣器","amber")]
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
