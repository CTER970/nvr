# EF-REC-01 历史证据与复测材料

2026 年 12 月 14 日的断流实验使用 IMX6ULL 和替代视频源。前七项是 `.zcode/env_check_2026-12-13/` 对应文件的原样副本，目录名取任务开始日。最后一项为 12 月 18 日实流记录选段。校验值按归档时的原始字节计算。历史报告中其余相对路径指向当时的实验目录，以下清单列出随本任务移交的范围。

| 来源或选段 | SHA-256 |
|---|---|
| [环境验证报告.md](环境验证报告.md) | `3350124981195f2be69ab825e67a01dda8731f8a4808b8b1dff1d93c7d5d8f9c` |
| [stage3/70_interruption_test.txt](70_interruption_test.txt) | `ad7bf9192e36dbaf35b38fd6fea7bf862de93168cc26b1882d1dc565a2d8bf42` |
| [stage3/interruption_test.sh](interruption_test.sh) | `1bac5a1e92ca60b9fbee8656b8f5fd467db34a5f42e80d067c6f7defdb8c7f6a` |
| [scripts/rtsp_test_server.py](rtsp_test_server.py) | `295d66b9508349d0e89f4a04a1a1f216d505a58b4ccd50950acf711a7500a0c9` |
| [stage3/encode_medium.sh](encode_medium.sh) | `566f3b14462c6f5c4bff32284895d45591aa9ff36074dbe51ba4dc4bc0f49c87` |
| [stage3/vm_make_deploy.sh](vm_make_deploy.sh) | `157f2801e8c0d005477a4b84e85ab77d48b78a0384604d7160c68f51d64796a8` |
| [stage3/board_deploy_start.sh](board_deploy_start.sh) | `bf5d7321f79bba80cd3a58f57dc8f1364733a27f2ce35ca45c64b26c776465b3` |
| [12 月 18 日晚间真源实测摘录](真源实测摘录.txt) | `e9688c2943d1c6bc6fe9c2a8f7a15e55699cc887f0f7519ca840f26b9e49c37f` |

断流记录第 1 行为采集日期，第 14–49 行为状态快照，第 96–621 行包括 462 次写失败和 22 次触发重连，第 644 行起为时间戳诊断。预览错误不能换算为画面冻结时长。首段 1 秒见验证报告 F2，未随包提供原始视频，按 [18 号计划 D1](../18_断流自恢复一周开发计划书_2026-12-18.md) 重新生成并核验样本。

脚本仅为历史参考。`vm_make_deploy.sh` 会删除旧打包目录，`board_deploy_start.sh` 使用固定存储和启动路径，`interruption_test.sh` 按命令行匹配进程，`encode_medium.sh` 会覆盖输出文件。复测使用独立目录并限定本轮进程。`rtsp_test_server.py` 的 `serving rtsp://` 日志在开始监听后输出，复测需独立采集并记录本轮单调时间。
