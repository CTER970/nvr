# EdgeFusion Smart NVR｜流程图 Mermaid 源码

> 与 `EdgeFusion_Smart_NVR_项目汇报.pptx` 配套（第 19–21 页对应本轮审阅副本 `EdgeFusion_Smart_NVR_项目汇报_EF-REC-01审阅版.pptx`；第 17–18 页为 2026-12-18 规划稿，2026-12-24 起以第 19–21 页呈现候选版实现与单轮预验）。PPT 内流程图全部为 PowerPoint 原生可编辑形状；本文件提供对应逻辑的 Mermaid 版本，方便在支持 Mermaid 的编辑器里调整或复用。两边的节点拆分粒度和布局不完全一致（PPT 为手工版式，Mermaid 为自动布局），对外以 PPT 为准。
>
> **统一图例**：蓝色=处理模块，青色=关键数据实体，黄色=持久化存储，紫色=外部系统/接口，深色=控制面；实线=业务数据流，虚线=配置/控制流，红色=异常、降级或报警分支。主方向统一为从左到右（`LR`）。
>
> **业务链编号**（与项目文档一致）：A 录像、B 预览、C 云 AI 事件、D Web 与配置、E RTSP 转发。

## 统一样式（各图均使用）

```mermaid
flowchart LR
    P["处理模块"] --> D["关键数据实体"] --> S[("持久化存储")]
    E["外部系统 / 接口"] -. "配置 / 控制" .-> P
    P -. "异常 / 降级" .-> X["异常分支"]
    K["控制面"] -. "热更新 / 参数下发" .-> P
    classDef process fill:#EAF0FF,stroke:#2F6BFF,color:#172B4D,stroke-width:1.5px;
    classDef data fill:#E5F7F5,stroke:#0E9F9A,color:#172B4D,stroke-width:1.5px;
    classDef storage fill:#FFF4DB,stroke:#D98B18,color:#172B4D,stroke-width:1.5px;
    classDef external fill:#F0EBFF,stroke:#7656D6,color:#172B4D,stroke-width:1.5px;
    classDef danger fill:#FDECEF,stroke:#D94B64,color:#172B4D,stroke-width:1.5px;
    classDef control fill:#12314B,stroke:#31506A,color:#FFFFFF,stroke-width:1.5px;
    class P process; class D data; class S storage; class E external; class X danger; class K control;
```

## 第 3 页｜角色与系统边界

```mermaid
flowchart LR
    V821["V821 端侧摄像头<br/>视频生产者：采集 / ISP / H.264 硬编码<br/>输出 RTSP 主码流，不录像、不做云端检测"]
    CLOUD["云端多模态模型<br/>智能服务：接收 prompt + JPEG data URL<br/>返回视觉分析文本"]
    CLIENT["浏览器 / 播放器<br/>用户与客户端：经 HTTP / RTSP 消费结果"]
    LOCAL["本地存储与 GPIO<br/>数据与执行器：MP4 / SQLite / JPEG / 配置<br/>LED 与蜂鸣器"]
    HUB["IMX6ULL 边侧网关（系统枢纽）<br/>拉流 · 录像 · 抽帧 · 转发<br/>事件库 · Web · 配置 · 报警"]

    V821 -->|"RTSP · H.264 压缩流"| HUB
    HUB -->|"HTTPS 请求：JPEG 上行"| CLOUD
    CLOUD -->|"分析文本下行"| HUB
    CLIENT -->|"HTTP / RTSP 请求"| HUB
    HUB -->|"MJPEG · MP4 · JSON 响应"| CLIENT
    HUB -->|"MP4 / SQLite / JPEG 落盘；GPIO 输出"| LOCAL

    classDef process fill:#EAF0FF,stroke:#2F6BFF,color:#172B4D,stroke-width:1.5px;
    classDef storage fill:#FFF4DB,stroke:#D98B18,color:#172B4D,stroke-width:1.5px;
    classDef external fill:#F0EBFF,stroke:#7656D6,color:#172B4D,stroke-width:1.5px;
    class V821,HUB process; class LOCAL storage; class CLOUD,CLIENT external;
```

## 第 5 页｜五条业务链协同

五条链共享同一进程：源流只拉一次；录像与转发不转码；JPEG 只保留最新一张；事件通过订阅联动；配置集中下发。

```mermaid
flowchart LR
    subgraph A["A 录像链"]
        A1["每个视频 AVPacket"] --> A2["recorder：等关键帧 → remux → 分段 → 清理"] --> A3["MP4 → Web 列表 / Range 回放"]
    end
    subgraph B["B 预览链"]
        B1["旁路视频包（按帧率节流）"] --> B2["frame_grabber：软解 → 缩放 → 最新 JPEG"] --> B3["Web MJPEG / 抓拍"]
    end
    subgraph C["C 云 AI 事件链"]
        C1["AI 线程周期取最新 JPEG"] --> C2["cloud_ai 识别 → event_bus 入库 + 快照 + 订阅"] --> C3["SQLite / 快照；alarm → GPIO"]
    end
    subgraph D["D Web 与配置链"]
        D1["浏览器 HTTP 请求"] --> D2["web：路由与聚合；conf：校验、原子保存、热更新"] --> D3["状态 JSON / 文件 / 运行参数下发"]
    end
    subgraph E["E 转发链"]
        E1["每个视频包（第三路）"] --> E2["rtsp_server：切 NALU → RTP 单包 / FU-A"] --> E3["VLC / ffmpeg / NVR"]
    end
```

## 第 4 页｜端到端整体架构与数据流总图

```mermaid
flowchart LR
    CAM["GC2083<br/>MIPI CSI"] --> V["V821 端侧<br/>VI → ISP → VENC<br/>H.264 硬编码"]
    V -->|"RTSP :8554/ch0"| R["stream_receiver<br/>av_read_frame<br/>AVPacket 唯一生产者"]

    R -->|"只读借用"| REC["recorder<br/>关键帧起段 / remux"]
    REC --> MP4[("storage_dir<br/>fragmented MP4")]
    MP4 --> WREC["Web<br/>录像列表 / Range"]
    WREC --> BROWSER["浏览器<br/>回放 / 下载"]

    R -->|"只读借用"| FG["frame_grabber<br/>软解 / 节流 / 缩放 / JPEG"]
    FG --> LATEST["最新 JPEG 缓存<br/>内存，仅 1 张"]
    LATEST -->|"get_jpeg 拷贝"| WM["Web MJPEG<br/>预览 / 抓拍"]
    WM --> BROWSER
    LATEST -->|"get_jpeg 拷贝"| AI["cloud_ai<br/>周期取帧"]
    AI -->|"HTTPS / Base64 data URL"| CLOUD["OpenAI 兼容<br/>多模态视觉模型"]
    CLOUD -->|"模型文本 / JSON"| AI
    AI -->|"非 none：event_t + JPEG"| EB["event_bus<br/>持久化 + 订阅通知"]
    EB --> DB[("SQLite events")]
    EB --> SNAP[("snapshots<br/>evt_id.jpg")]
    EB --> ALARM["alarm<br/>类型 + 置信度过滤"]
    ALARM --> GPIO["LED / 蜂鸣器<br/>GPIO sysfs"]
    DB --> WEVENT["Web<br/>事件列表 / 详情"]
    SNAP --> WEVENT
    WEVENT --> BROWSER

    R -->|"只读借用"| RS["rtsp_server<br/>NALU → RTP / FU-A"]
    RS -->|"TCP interleaved / UDP"| VLC["VLC / ffmpeg / NVR"]

    BROWSER -. "POST /api/config" .-> CONF["web + conf<br/>校验 / 原子保存 / 热更新"]
    CONF -. "参数下发" .-> AI
    CONF -. "参数下发" .-> ALARM
    CONF -. "fps" .-> FG
    CONF -. "segment_seconds" .-> REC

    classDef process fill:#EAF0FF,stroke:#2F6BFF,color:#172B4D,stroke-width:1.5px;
    classDef data fill:#E5F7F5,stroke:#0E9F9A,color:#172B4D,stroke-width:1.5px;
    classDef storage fill:#FFF4DB,stroke:#D98B18,color:#172B4D,stroke-width:1.5px;
    classDef external fill:#F0EBFF,stroke:#7656D6,color:#172B4D,stroke-width:1.5px;
    classDef control fill:#12314B,stroke:#31506A,color:#FFFFFF,stroke-width:1.5px;
    class V,R,REC,FG,AI,EB,ALARM,RS,WREC,WM,WEVENT process;
    class LATEST data;
    class CONF control;
    class MP4,DB,SNAP storage;
    class CAM,CLOUD,BROWSER,GPIO,VLC external;
```

## 第 6 页｜V821 端侧视频源

```mermaid
flowchart LR
    START["sample_rtsp 启动<br/>加载 sample_rtsp.conf"] --> VI["VI 采集<br/>创建 Vipp / VirChn"]
    CAM["GC2083<br/>MIPI CSI"] --> VI
    VI --> ISP["ISP 图像处理"]
    ISP --> VENC["VENC H.264 硬件编码<br/>码率控制"]
    VENC --> RTSP["RTSP Server<br/>Wi-Fi 推流"]
    RTSP -->|"rtsp://V821-IP:8554/ch0"| GW["IMX6ULL<br/>stream_receiver"]
    NOTE["边界：端侧不录像<br/>不做云端视觉检测"] -.-> RTSP

    classDef process fill:#EAF0FF,stroke:#2F6BFF,color:#172B4D,stroke-width:1.5px;
    classDef data fill:#E5F7F5,stroke:#0E9F9A,color:#172B4D,stroke-width:1.5px;
    classDef external fill:#F0EBFF,stroke:#7656D6,color:#172B4D,stroke-width:1.5px;
    class VI,ISP,VENC,RTSP process; class START data; class CAM,GW,NOTE external;
```

## 第 7 页｜stream_receiver 拉流与三路扇出

```mermaid
flowchart LR
    START["main<br/>stream_receiver_start"] --> OPEN["open_input<br/>打开 RTSP / 找视频流"]
    OPEN --> INIT["首次连接后初始化<br/>recorder / frame_grabber / rtsp_server"]
    INIT --> READ["av_read_frame<br/>得到 AVPacket"]
    READ --> CHECK{"是当前视频流？"}
    CHECK -->|"否"| UNREF["av_packet_unref"]
    CHECK -->|"是"| REC["recorder_write_packet"]
    REC --> FG["frame_grabber_feed"]
    FG --> RS["rtsp_server_on_packet"]
    RS --> UNREF
    UNREF --> LOOP{"g_running？"}
    LOOP -->|"是"| READ

    OPEN -. "打开失败：等待 rtsp_reconnect_s" .-> OPEN
    READ -. "读包失败：关闭输入后重连" .-> OPEN
    REC -. "连续写失败 >20 次：断开重连" .-> OPEN
    INIT -. "JPEG 初始化失败：预览/上云降级，录像继续" .-> READ
    INIT -. "RTSP 初始化失败：转发降级，录像继续" .-> READ
    INIT -. "recorder 创建失败：拉流线程退出" .-> FATAL["无视频数据生产者"]

    classDef process fill:#EAF0FF,stroke:#2F6BFF,color:#172B4D,stroke-width:1.5px;
    classDef data fill:#E5F7F5,stroke:#0E9F9A,color:#172B4D,stroke-width:1.5px;
    classDef danger fill:#FDECEF,stroke:#D94B64,color:#172B4D,stroke-width:1.5px;
    class OPEN,INIT,REC,FG,RS process; class START,READ,UNREF data; class FATAL danger;
```

## 第 8 页｜recorder 分段录像与磁盘清理

```mermaid
flowchart LR
    PKT["AVPacket<br/>is_key + ts"] --> WAIT{"waiting_key？"}
    WAIT -->|"是"| KEY{"当前包是关键帧？"}
    KEY -->|"否"| DROP["丢弃非关键帧<br/>返回 0"]
    KEY -->|"是"| OPEN["open_segment<br/>复制 codecpar / 打开 MP4"]
    WAIT -->|"否"| DUE{"已写文件头<br/>且关键帧<br/>且段到期？"}
    OPEN --> DUE
    DUE -->|"是"| CLOSE["close_segment<br/>写 trailer / 关闭文件"]
    CLOSE --> CLEAN["cleanup_disk<br/>低于阈值删最旧 MP4<br/>跳过当前段"]
    CLEAN --> OPEN2["open_segment<br/>开启新段"]
    OPEN2 --> HEADER["每段写一次 Header<br/>fragmented MP4"]
    DUE -->|"否"| HEADER
    HEADER --> CLONE["av_packet_clone<br/>重打时间戳"]
    CLONE --> WRITE["av_interleaved_write_frame"]
    WRITE --> MP4[("storage_dir<br/>rec_时间_序号.mp4")]
    WRITE -. "写失败：返回 -1<br/>由上游累计错误" .-> ERR["当前包未写入"]
    MP4 --> WEB["Web<br/>列表 / Range 回放 / 下载"]

    classDef process fill:#EAF0FF,stroke:#2F6BFF,color:#172B4D,stroke-width:1.5px;
    classDef data fill:#E5F7F5,stroke:#0E9F9A,color:#172B4D,stroke-width:1.5px;
    classDef storage fill:#FFF4DB,stroke:#D98B18,color:#172B4D,stroke-width:1.5px;
    classDef external fill:#F0EBFF,stroke:#7656D6,color:#172B4D,stroke-width:1.5px;
    classDef danger fill:#FDECEF,stroke:#D94B64,color:#172B4D,stroke-width:1.5px;
    class OPEN,CLOSE,CLEAN,OPEN2,HEADER,CLONE,WRITE process; class PKT data; class MP4 storage; class WEB external; class DROP,ERR danger;
```

## 第 9 页｜frame_grabber JPEG 抽帧与共享缓存

```mermaid
flowchart LR
    PKT["视频 AVPacket<br/>拉流线程串行喂入"] --> DEC["H.264 软解码<br/>avcodec"]
    DEC --> THROTTLE{"达到 target_fps<br/>产出间隔？"}
    THROTTLE -->|"否"| SKIP["跳过本次 JPEG 产出"]
    THROTTLE -->|"是"| SCALE["swscale<br/>等比缩放 / YUVJ420P"]
    SCALE --> ENC["MJPEG 编码"]
    ENC --> LOCK["加锁覆盖最新缓存<br/>g_jpeg / g_jpeg_size"]
    LOCK --> CACHE["最新 JPEG<br/>内存，仅 1 张"]
    CACHE -->|"get_jpeg：malloc 拷贝"| AI["cloud_ai<br/>用完 free"]
    CACHE -->|"get_jpeg：malloc 拷贝"| WEB["Web MJPEG / 抓拍<br/>用完 free"]
    DEC -. "坏包 / 送包失败：跳过" .-> SKIP
    ENC -. "编码失败：放弃当前帧<br/>不影响录像/转发" .-> SKIP

    classDef process fill:#EAF0FF,stroke:#2F6BFF,color:#172B4D,stroke-width:1.5px;
    classDef data fill:#E5F7F5,stroke:#0E9F9A,color:#172B4D,stroke-width:1.5px;
    classDef external fill:#F0EBFF,stroke:#7656D6,color:#172B4D,stroke-width:1.5px;
    classDef danger fill:#FDECEF,stroke:#D94B64,color:#172B4D,stroke-width:1.5px;
    class DEC,SCALE,ENC,LOCK process; class PKT,CACHE data; class AI,WEB external; class SKIP danger;
```

## 第 10 页｜cloud_ai 云端视觉分析

```mermaid
flowchart LR
    TIMER["AI 线程周期<br/>启动时由 ai_fps 计算间隔"] --> GATE{"ai_enable=1<br/>且 token 非空？"}
    GATE -->|"否"| LOCAL["纯本地模式<br/>不调用云，线程返回"]
    GATE -->|"是"| GET["frame_grabber_get_jpeg<br/>取得最新 JPEG 拷贝"]
    GET --> BODY["Base64 → data URL<br/>prompt + model + messages"]
    BODY --> POST["HTTPS POST<br/>base_url/chat/completions"]
    POST --> RESP{"传输成功<br/>且 HTTP 200？"}
    RESP -->|"否"| FAIL["记录日志<br/>放弃当前帧，进入下一轮"]
    RESP -->|"是"| PARSE["解析 choices[0].message.content<br/>截取 JSON → event_t"]
    PARSE --> VALID{"JSON 合法？"}
    VALID -->|"否"| FAIL
    VALID -->|"是"| NONE{"event_type = none？"}
    NONE -->|"是"| SKIP["不发布事件<br/>避免刷库"]
    NONE -->|"否"| PUB["event_bus_publish<br/>event_t + 同一帧 JPEG"]
    PUB --> NEXT["释放 JPEG<br/>等待下一轮"]
    SKIP --> NEXT
    FAIL --> NEXT

    classDef process fill:#EAF0FF,stroke:#2F6BFF,color:#172B4D,stroke-width:1.5px;
    classDef data fill:#E5F7F5,stroke:#0E9F9A,color:#172B4D,stroke-width:1.5px;
    classDef external fill:#F0EBFF,stroke:#7656D6,color:#172B4D,stroke-width:1.5px;
    classDef danger fill:#FDECEF,stroke:#D94B64,color:#172B4D,stroke-width:1.5px;
    class BODY,PARSE,PUB process; class TIMER,GET,NEXT data; class POST external; class LOCAL,FAIL,SKIP danger;
```

## 第 11 页｜event_bus 事件入库与 alarm 报警

```mermaid
flowchart LR
    PUB["event_bus_publish<br/>event_t + 触发 JPEG"] --> INSERT["持锁 INSERT events<br/>回填 id / created_at"]
    INSERT --> OK{"INSERT 成功？"}
    OK -->|"否"| FAIL["返回 -1<br/>不通知订阅者"]
    OK -->|"是"| SNAP["保存 evt_id.jpg<br/>UPDATE jpeg_path"]
    SNAP --> SNAPOK{"快照写入成功？"}
    SNAPOK -->|"否"| KEEPEVENT["保留已入库事件<br/>jpeg_path 可为空"]
    SNAPOK -->|"是"| CLEAN["按剩余空间清理旧快照"]
    KEEPEVENT --> NOTIFY["复制订阅者名单<br/>放锁后同步回调"]
    CLEAN --> NOTIFY
    NOTIFY --> FILTER{"alarm：类型匹配<br/>且置信度达标？"}
    FILTER -->|"否"| IGNORE["不产生报警请求"]
    FILTER -->|"是"| COND["g_pending=持续秒数<br/>condition signal"]
    COND --> THREAD["alarm_thread<br/>GPIO 高 → 逐秒等待 → GPIO 低"]
    SNAP --> DB[("SQLite events")]
    SNAP --> JPG[("snapshots/evt_id.jpg")]
    DB --> WEB["Web 事件列表 / 详情"]
    JPG --> WEB

    classDef process fill:#EAF0FF,stroke:#2F6BFF,color:#172B4D,stroke-width:1.5px;
    classDef data fill:#E5F7F5,stroke:#0E9F9A,color:#172B4D,stroke-width:1.5px;
    classDef storage fill:#FFF4DB,stroke:#D98B18,color:#172B4D,stroke-width:1.5px;
    classDef external fill:#F0EBFF,stroke:#7656D6,color:#172B4D,stroke-width:1.5px;
    classDef danger fill:#FDECEF,stroke:#D94B64,color:#172B4D,stroke-width:1.5px;
    class INSERT,SNAP,CLEAN,NOTIFY,COND,THREAD process; class PUB data; class DB,JPG storage; class WEB external; class FAIL,KEEPEVENT,IGNORE danger;
```

## 第 12 页｜rtsp_server 控制面与媒体面

```mermaid
flowchart LR
    subgraph CTRL["RTSP 控制面"]
        CLIENT["VLC / ffmpeg / NVR"] --> SIGNAL["OPTIONS / DESCRIBE<br/>SETUP / PLAY"]
        SIGNAL --> SDP["SDP：从 codecpar<br/>提取 SPS / PPS"]
        SIGNAL --> PLAY["PLAY：置 playing<br/>加入客户端链表"]
        SIGNAL --> KEEP["GET_PARAMETER：保活<br/>TEARDOWN：移除会话"]
    end

    PKT["源 AVPacket + 源流 time_base"] --> NALU["parse_nalus<br/>按 Annex B 起始码切分 NALU<br/>avcC extradata 只用于生成 SDP"]
    NALU --> SIZE{"NALU 是否超过<br/>单 RTP 载荷？"}
    SIZE -->|"否"| SINGLE["单 NAL RTP 包"]
    SIZE -->|"是"| FUA["FU-A 分片<br/>多个 RTP 包"]
    SINGLE --> SEND["遍历 PLAY 客户端<br/>TCP interleaved / UDP"]
    FUA --> SEND
    PLAY --> SEND
    SEND --> CLIENT
    SEND -. "UDP EAGAIN：丢当前包" .-> DROP["跳过"]
    SEND -. "连续发送失败 >3" .-> STOP["playing=0<br/>停止向该客户端发送"]
    SEND -. "TCP 同步阻塞发送<br/>慢客户端可能反压拉流线程" .-> RISK["工程边界"]
    SIGNAL -. "控制连接在监听线程里串行处理<br/>前一个客户端不断开，后一个的请求得不到响应" .-> RISK

    classDef process fill:#EAF0FF,stroke:#2F6BFF,color:#172B4D,stroke-width:1.5px;
    classDef data fill:#E5F7F5,stroke:#0E9F9A,color:#172B4D,stroke-width:1.5px;
    classDef external fill:#F0EBFF,stroke:#7656D6,color:#172B4D,stroke-width:1.5px;
    classDef danger fill:#FDECEF,stroke:#D94B64,color:#172B4D,stroke-width:1.5px;
    class SIGNAL,SDP,PLAY,KEEP,NALU,SINGLE,FUA,SEND process; class PKT data; class CLIENT external; class DROP,STOP,RISK danger;
```

## 第 13 页｜Web 路由、预览、回放与查询

```mermaid
flowchart LR
    BROWSER["浏览器<br/>HTTP GET / POST"] --> ROUTER["web.handle_client_inner<br/>解析请求行 / Header / Body<br/>按路径路由"]
    ROUTER -->|"GET /stream"| MJPEG["serve_mjpeg<br/>轮询最新 JPEG 拷贝<br/>一次 GET 后持续 multipart 推送"]
    ROUTER -->|"GET /api/snapshot"| SNAPSHOT["serve_snapshot_jpeg"]
    MJPEG --> FG["frame_grabber 最新 JPEG"]
    SNAPSHOT --> FG
    ROUTER -->|"GET /api/recordings"| RECLIST["扫描 MP4 目录<br/>返回列表 JSON"]
    ROUTER -->|"GET /rec/name + Range"| RANGE["serve_file<br/>200 全量 / 206 部分内容<br/>Range 越界时收窄到文件范围，不回 416"]
    RECLIST --> MP4[("storage_dir/*.mp4")]
    RANGE --> MP4
    ROUTER -->|"GET /api/events 或 /api/event/id"| EVENTS["event_bus 查询<br/>分页 / 类型 / 详情"]
    EVENTS --> DB[("SQLite events")]
    ROUTER -->|"GET /snap/evt_id.jpg"| SNAP["读取事件快照"]
    SNAP --> JPG[("snapshots/evt_id.jpg")]
    ROUTER -->|"GET /api/status"| STATUS["聚合拉流 / 录像<br/>RTSP 客户端 / AI / 事件统计"]
    ROUTER -->|"GET/POST /api/config"| CONF["配置读取（token 掩码）/ 校验保存 / 热更新"]
    ROUTER -->|"其他 GET"| STATIC["web_root 静态资源 / SPA"]
    SNAPSHOT -. "无最新帧 → 503" .-> ERR["失败响应"]
    RANGE -. "文件不存在 → 404<br/>路径含 .. → 403" .-> ERR

    classDef process fill:#EAF0FF,stroke:#2F6BFF,color:#172B4D,stroke-width:1.5px;
    classDef data fill:#E5F7F5,stroke:#0E9F9A,color:#172B4D,stroke-width:1.5px;
    classDef storage fill:#FFF4DB,stroke:#D98B18,color:#172B4D,stroke-width:1.5px;
    classDef external fill:#F0EBFF,stroke:#7656D6,color:#172B4D,stroke-width:1.5px;
    classDef danger fill:#FDECEF,stroke:#D94B64,color:#172B4D,stroke-width:1.5px;
    class ROUTER,MJPEG,SNAPSHOT,RECLIST,RANGE,EVENTS,SNAP,STATUS,CONF,STATIC process; class FG data; class MP4,DB,JPG storage; class BROWSER external; class ERR danger;
```

## 第 14 页｜配置热更新与进程生命周期

```mermaid
flowchart LR
    POST["浏览器<br/>POST /api/config"] --> PARSE["以 Web 当前配置为底<br/>只覆盖请求中出现的字段"]
    PARSE --> VALIDATE{"全量字段校验通过？"}
    VALIDATE -->|"否"| E400["400<br/>配置与模块均不变更"]
    VALIDATE -->|"是"| SAVE["conf_save<br/>写 .tmp → fflush/fsync → rename"]
    SAVE --> SAVEOK{"保存成功？"}
    SAVEOK -->|"否"| E500["500<br/>尚未下发模块"]
    SAVEOK -->|"是"| HOT["conf_apply_hot"]
    HOT --> LOG["log_set_level"]
    HOT --> ALARM["alarm_reload"]
    HOT --> AI["cloud_ai_reload<br/>开关翻转时热启停<br/>token 不在热更新范围"]
    HOT --> FG["frame_grabber_set_target_fps"]
    HOT --> REC["stream_receiver_set_segment_seconds"]
    HOT --> COPY["最后更新 Web 的 g_cfg 副本<br/>返回 200"]

    subgraph LIFE["进程生命周期"]
        START["conf_load"] --> EB["event_bus_init"] --> AL["alarm_init"] --> SR["stream_receiver_start"] --> CA["cloud_ai_start"] --> WEB["web_start"] --> WAIT["主线程等待 SIGINT/SIGTERM"]
        WAIT --> STOP["逆序停止<br/>web → cloud_ai → stream_receiver → alarm → event_bus"]
    end

    classDef process fill:#EAF0FF,stroke:#2F6BFF,color:#172B4D,stroke-width:1.5px;
    classDef data fill:#E5F7F5,stroke:#0E9F9A,color:#172B4D,stroke-width:1.5px;
    classDef external fill:#F0EBFF,stroke:#7656D6,color:#172B4D,stroke-width:1.5px;
    classDef danger fill:#FDECEF,stroke:#D94B64,color:#172B4D,stroke-width:1.5px;
    class PARSE,SAVE,HOT,LOG,ALARM,AI,FG,REC,EB,AL,SR,CA,WEB,STOP process; class COPY,WAIT data; class POST,START external; class E400,E500 danger;
```

## 第 17 页｜改进一：断流与录像安全薄弱链路（当前实然）

本页定位改造范围：核心是 **A 录像链的断流收尾、跨会话续录与状态发布**；frame_grabber / rtsp_server 是关联恢复对象，Web 回放和云 AI 不是故障根因所在。

```mermaid
flowchart LR
    V["V821<br/>H.264 / RTSP 输入"] --> SR["stream_receiver<br/>拉流 · 重连 · 三路扇出"]
    SR --> R["recorder<br/>remux · 分段"]
    R --> MP4[("fragmented MP4<br/>当前录像段")]
    MP4 --> W["Web<br/>回放 · /api/status"]
    W --> B["浏览器<br/>回放 / 状态展示"]

    SR -. "断流只关输入<br/>旧段未关、解码器未清" .-> X1["① 断流收尾缺失"]
    R -. "重连沿用旧段<br/>新会话时间戳回退" .-> X2["② 跨会话状态未隔离"]
    MP4 -. "DTS 非单调<br/>写失败后再触发重连" .-> X3["③ 写失败 / 重连循环"]
    W -. "recording 由旧上下文派生<br/>直接读取拉流线程对象" .-> X4["④ 状态误报 / 读取竞态"]

    CORE["核心必做：断流关旧段；新会话等关键帧开新段；状态机与安全快照；网络/存储错误分离；指标与自动化验证"] -.-> SR
    EXT["关联 / 扩展：frame_grabber 清态；codecpar 变化时重建录像、JPEG、RTSP；存储异常独立恢复"] -.-> R

    classDef process fill:#EAF0FF,stroke:#2F6BFF,color:#172B4D,stroke-width:1.5px;
    classDef storage fill:#FFF4DB,stroke:#D98B18,color:#172B4D,stroke-width:1.5px;
    classDef external fill:#F0EBFF,stroke:#7656D6,color:#172B4D,stroke-width:1.5px;
    classDef danger fill:#FDECEF,stroke:#D94B64,color:#172B4D,stroke-width:1.5px;
    classDef control fill:#12314B,stroke:#31506A,color:#FFFFFF,stroke-width:1.5px;
    class SR,R,W process; class MP4 storage; class V,B external; class X1,X2,X3,X4 danger; class CORE,EXT control;
```

历史实测证据来自 IMX6ULL + 替代 RTSP 源：停源 60 秒后，140 秒内出现 22 轮异常重连、462 次写帧失败，`recording` 仍为 true，重启进程才恢复；真实 V821 源仍需复测。

## 第 18 页｜改进一：目标处理模式（目标设计，尚未实现）

```mermaid
flowchart LR
    REC["RECORDING<br/>正常写当前 MP4 段"] -->|"断流 / 读失败"| LOST["STREAM_LOST<br/>统一断流收尾"]
    LOST -->|"进入重连"| RETRY["RECONNECTING<br/>只重建 RTSP 会话"]
    RETRY -->|"连接成功"| WAIT["WAIT_KEYFRAME<br/>新会话不续旧段"]
    WAIT -->|"首个关键帧"| NEW["RECORDING · 新段<br/>独立时间戳 / 可回放"]

    REC -->|"每个 AVPacket"| REMUX["remux 写当前段<br/>更新最后写入时间"]
    LOST --> CLEAN["新增 recorder_on_stream_lost<br/>close_segment + waiting_key=1<br/>解码器 flush"]
    RETRY --> CHECK{"新旧 codecpar<br/>是否变化？"}
    CHECK -->|"是"| REBUILD["重建录像 / JPEG / RTSP 下游"]
    CHECK -->|"否"| REUSE["保留可复用资源"]
    REBUILD --> WAIT
    REUSE --> WAIT
    WAIT --> KEY["非关键帧丢弃<br/>首个关键帧开新 MP4<br/>旧段不再追加"]
    NEW --> OBS["记录重连次数 / 恢复耗时<br/>发布新段与 RECORDING"]

    REC -. "录像写失败" .-> STORE["存储异常<br/>错误分离必做；独立恢复扩展"]
    STORE --> SERR["关闭 / 隔离异常段<br/>RECORD_ERROR + last_error<br/>巡检 / 退避重试，不触发网络重连"]
    SERR -. "存储恢复后" .-> WAIT

    REC -. "状态迁移" .-> SNAP["安全状态快照<br/>connected / recording / cur_segment<br/>reconnect_count / recovery_ms / last_error"]
    LOST -. "状态迁移" .-> SNAP
    RETRY -. "状态迁移" .-> SNAP
    NEW -. "状态迁移" .-> SNAP
    SNAP -->|"Web 只读快照<br/>不直接解引用 g_ic / g_rec"| API["GET /api/status"]

    classDef process fill:#EAF0FF,stroke:#2F6BFF,color:#172B4D,stroke-width:1.5px;
    classDef data fill:#E5F7F5,stroke:#0E9F9A,color:#172B4D,stroke-width:1.5px;
    classDef storage fill:#FFF4DB,stroke:#D98B18,color:#172B4D,stroke-width:1.5px;
    classDef external fill:#F0EBFF,stroke:#7656D6,color:#172B4D,stroke-width:1.5px;
    classDef danger fill:#FDECEF,stroke:#D94B64,color:#172B4D,stroke-width:1.5px;
    classDef success fill:#E8F6EE,stroke:#2C9A62,color:#2C9A62,stroke-width:1.5px;
    class RETRY,REMUX,REBUILD,REUSE,KEY,OBS,API process; class WAIT,SNAP data; class REC,NEW success; class LOST,CLEAN,STORE,SERR danger; class CHECK storage;
```

验收重点：停源再恢复后能自动生成可解码的新 MP4 段；断流期间 `recording=false`；存储错误不触发网络重连；重连次数、恢复耗时和最近错误可观察；真实 V821 源与稳态场景需另行回归。

## 第 19 页｜断流自恢复：故障和影响（12-24 可控源单轮对照）

本页链路图把 A 录像链和 B 预览旁路分开画；故障动作明确为本机可控源停 60 秒再启动，不与断 Wi-Fi 或 12-19 V821 真源历史基线混轮。

```mermaid
flowchart LR
    subgraph A["A 录像主链（remux，不转码）"]
        S1["视频源（原 V821，本轮换本机可控源）"] --> RX["拉流线程 av_read_frame"] --> REC["recorder 写 MP4"] --> SEG[("MP4 分段文件")] --> ST["录像列表与回放"]
    end
    subgraph B["B 预览旁路（软解出 JPEG）"]
        S2["同一输入码流包"] --> FG["frame_grabber 软解·节流"] --> MJ["MJPEG 编码（输入带 PTS）"] --> JC["最新 JPEG 缓存"] --> WEB["Web 预览 /stream"]
    end
    INJ["故障动作：本机 rtsp_test_server.py 停 60 秒再启动（非断 Wi-Fi/拔电）"] -.-> S1
    OLD["旧版：状态仍报录制中 · 无新段 · 预览换一张后冻结"] -.-> SEG
    NEW["候选版（单轮预验）：断流当秒未录制 · 封口旧段开新段 · 预览持续更新"] -.-> SEG
    classDef process fill:#EAF0FF,stroke:#2F6BFF,color:#172B4D,stroke-width:1.5px;
    classDef data fill:#E5F7F5,stroke:#0E9F9A,color:#172B4D,stroke-width:1.5px;
    classDef storage fill:#FFF4DB,stroke:#D98B18,color:#172B4D,stroke-width:1.5px;
    classDef external fill:#F0EBFF,stroke:#7656D6,color:#172B4D,stroke-width:1.5px;
    classDef danger fill:#FDECEF,stroke:#D94B64,color:#172B4D,stroke-width:1.5px;
    class RX,REC,ST,FG,MJ,WEB process; class JC data; class SEG storage; class S1,S2 external; class OLD,INJ danger; class NEW data;
```

## 第 20 页｜断流自恢复：日志定位与修复前后时序

双泳道表达「拉流线程」与「录像器/MP4 段」各自的动作；JPEG 与首段为独立问题，不与主因混同。

```mermaid
flowchart LR
    subgraph BEFORE["修复前（旧版）"]
        direction TB
        P1["拉流：av_read_frame 失败 break"] --> P2["收尾只关输入 avformat_close_input"] --> P3["重连 open_input 成功，复用旧 g_rec"] --> P4["新会话包写旧段，写错第 21 次再 break"]
        M1["录像：旧段开着 ofmt≠NULL，无人调 close_segment"] --> M2["ofmt/header_written/waiting_key 未改，段起点仍旧"] --> M3["waiting_key=0，不挡非关键帧"] --> M4["muxer 拒收 DTS（旧值 ≥ 新值）→ 写失败 -1，recording=true"]
        P2 -. 未通知录像器 .-> M2
        P4 -. 写入 .-> M4
    end
    subgraph AFTER["修复后（候选版已落地）"]
        direction TB
        Q1["拉流：av_read_frame<0，read_failed=1"] --> Q2["关输入后调 recorder_input_session_end（read_failed 且运行中）"] --> Q3["保留 g_rec，重连输入"] --> Q4["包交录像器；本轮无写错重连"]
        N1["录像：close_segment 写 trailer、关文件、清 ofmt/header_written、waiting_key=1、作废段基准"] --> N2["无打开段、回等关键帧"] --> N3["丢弃非关键帧，首个关键帧 open 新文件"] --> N4["单轮预验：旧段封口后可播，新段可解码"]
        Q2 -. 触发封口 .-> N1
        Q4 -. 关键帧到 .-> N3
    end
    J["JPEG 独立改动：编码器输入 pts = g_next_jpeg_pts++（不贴水印、不改网页、不重置编码器）"] -.-> Q4
    T["首段基准独立改动：段内首个有效时间戳建基准（优先 PTS 退 DTS），修误切非修拒写"] -.-> N3
    classDef process fill:#EAF0FF,stroke:#2F6BFF,color:#172B4D,stroke-width:1.5px;
    classDef danger fill:#FDECEF,stroke:#D94B64,color:#172B4D,stroke-width:1.5px;
    classDef success fill:#E8F6EE,stroke:#2C9A62,color:#2C9A62,stroke-width:1.5px;
    classDef data fill:#E5F7F5,stroke:#0E9F9A,color:#172B4D,stroke-width:1.5px;
    class P1,P2,P3,P4,M1,M2,M3,M4 danger; class Q1,Q2,Q3 process; class N1,N2,N3,Q4,N4 success; class J,T data;
```

## 第 21 页｜断流自恢复：单轮预验结果与边界（逻辑图）

本页在 PPT 里用日志文本、表格与三张内嵌快照呈现；下面是结论与边界的对应关系。

```mermaid
flowchart LR
    LOG["候选版 gateway.log：14:08:39 封口 → 14:09:05 新段 → 14:10:58 正常切下一段"] --> OK["单轮预验现象支持：续录、状态翻转、预览更新、首段时长恢复"]
    PIC["三张不同时刻快照 MD5 不同 + Invalid pts = 0"] --> OK
    TST["模块测试 6 用例退出码 0（其中 T6 观察型）"] --> OK
    OK -. 不等于正式验收 .-> LIM["边界：未签收 AC01–AC09"]
    LIM --> L1["12-19 168/8 是旧版真源停推流基线，其他真源轮次按工程交接单独判定"]
    LIM --> L2["本页不验证纯 Wi-Fi 或源时间戳续涨的整机表现"]
    LIM --> L3["S3 未做：cur_segment 残留旧名、单次写错状态未改、写错超限不封口、锁未补齐"]
    LIM --> L4["断流发现延时约 40s、RTSP 转发时间戳、掉电恢复未优化"]
    classDef process fill:#EAF0FF,stroke:#2F6BFF,color:#172B4D,stroke-width:1.5px;
    classDef success fill:#E8F6EE,stroke:#2C9A62,color:#2C9A62,stroke-width:1.5px;
    classDef danger fill:#FDECEF,stroke:#D94B64,color:#172B4D,stroke-width:1.5px;
    class LOG,PIC,TST process; class OK success; class LIM,L1,L2,L3,L4 danger;
```

## 数据流核对依据

- `PROJECT_INTRO.md`：项目背景、端边云分工、模块职责、业务链路、接口与线程模型。
- `edgefusion_vision/README.md`：GC2083、V821、1080p@15fps / 2 Mbps 典型配置、RTSP 地址与端侧不录像边界。
- `edgefusion_gateway/src/main.c`：模块启动/停止顺序、三路视频分发、事件链、控制链。
- `stream_receiver.c`：RTSP 打开、AVPacket 所有权、三路扇出、重连与降级；第 17 页现状问题另核对断流收尾、录像器复用与无锁状态读取。
- `recorder.c`：关键帧起段、fragmented MP4、切段、旧段清理、Web 文件来源；第 17–18 页另核对 `waiting_key`、`close_segment`、写失败与 `recording` 派生。
- `frame_grabber.c`：软解、节流、缩放、MJPEG、最新帧缓存、独立拷贝所有权。
- `cloud_ai.c`：启用条件、请求构造、HTTPS、响应/JSON 解析、none 过滤、失败跳帧。
- `event_bus.c`：SQLite 入库、快照、订阅通知、入库/快照失败分支。
- `alarm.c`：类型/置信度过滤、条件变量、GPIO 报警线程。
- `rtsp_server.c`：RTSP 信令、RTP/FU-A、TCP/UDP、发送失败处理与慢客户端边界。
- `web.c` / `conf.c`：HTTP 路由、MJPEG、Range、事件/状态查询、配置校验、原子保存与热更新。
- MQTT 仅存在配置字段，业务代码未消费，因此不作为已实现数据流绘制。
- 第 19–21 页（2026-12-24，审阅副本）：当前候选源码 `stream_receiver.c`（`:185–190、194–212、226–235`）、`recorder.c`（`:66–83、225–243、264–352`）、`recorder.h`（`:34–42`）、`frame_grabber.c`（`:31、132–133、193–196`）；证据 `项目备考/EF-REC-01证据/2026-12-24_上板验证/`（README、两版 `gateway.log`/`stdout.log`/`sample.csv`/`status_raw.jsonl`/`file_checks.txt`/`module_tests_output.txt`）及 12-19 真源历史目录 `trial_140947_truesrc`。单轮预验不等于正式验收。
