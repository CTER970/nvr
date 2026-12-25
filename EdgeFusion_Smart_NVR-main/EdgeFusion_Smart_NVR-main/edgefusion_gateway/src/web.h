/*
 * web.h —— 网页服务对外接口: 自写的 HTTP 服务, 提供预览、录像回放、事件查看和配置修改
 * 使用方: main.c 的 main (web_start、web_stop)
 * 实现: web.c
 * 约定: 一个连接一个线程, 响应发完就断开. web_start 返回 0 只说明监听线程起来了,
 *       端口要等监听线程里 bind 成功才真的在监听
 */

#ifndef EDGEFUSION_WEB_H
#define EDGEFUSION_WEB_H

#include "conf.h"

/* 端点一览 (路由在 web.c 的 handle_client_inner):
 *   GET  /                  静态首页, 即 web_root 下的 index.html
 *   GET  /stream            MJPEG 实时预览
 *   GET  /api/status        汇总状态 JSON
 *   GET  /api/snapshot      单张 JPEG 抓图, 还没有帧时回 503
 *   GET  /api/recordings    录像段列表 JSON
 *   GET  /api/events        事件列表 JSON, 支持 limit、offset、type 三个查询参数
 *   GET  /api/event/<id>    单条事件 JSON, 没有这个 id 时回 404
 *   GET  /api/config        当前配置 JSON, token 和 mqtt_pass 已掩码
 *   POST /api/config        用 JSON 请求体更新配置: 校验, 保存, 再下发热更新的字段
 *   GET  /rec/<name>        一个录像段, 支持 HTTP Range
 *   GET  /snap/<name>       事件抓拍 JPEG, name 形如 evt_<id>.jpg
 *   GET  /<path>            web_root 下的其他静态文件
 *   其他                    POST 到别的路径回 404, 别的方法回 405
 */
/* 保存一份配置并启动监听线程; 成功返回 0, 线程创建失败返回 -1 */
int  web_start(const gateway_conf_t *cfg);
/* 关闭监听 socket 并等监听线程退出; 已经接进来的连接各自处理完才断开, 这里不等它们 */
void web_stop(void);

#endif
