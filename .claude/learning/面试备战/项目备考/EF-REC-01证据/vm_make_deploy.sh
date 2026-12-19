# Runs on vmbuild: assemble deploy artefacts (built binary, web assets, config derived from gateway.conf.example). No downloads.
sec(){ echo; echo "################ $* ################"; }
D=~/EdgeFusion_envcheck/deploy; rm -rf $D && mkdir -p $D
cd ~/EdgeFusion/edgefusion_gateway
cp build/edgefusion_gateway web/index.html web/app.js web/style.css config/gateway.conf.example $D/
cp $D/gateway.conf.example $D/gateway.conf
# site values for this environment check: substitute source on board loopback, eMMC app dir instead of the missing TF card (/mnt/extsd), 60 s segments
sed -i \
 -e 's#^rtsp_url = .*#rtsp_url = rtsp://127.0.0.1:9554/ch0#' \
 -e 's#^storage_dir = .*#storage_dir = /root/edgefusion/gateway/recordings#' \
 -e 's#^sqlite_db_path = .*#sqlite_db_path = /root/edgefusion/gateway/events.db#' \
 -e 's#^segment_seconds = .*#segment_seconds = 60\# (热)#' \
 -e 's#^log_file = .*#log_file = /root/edgefusion/gateway/logs/gateway.log#' \
 -e 's#^web_root = .*#web_root = /root/edgefusion/gateway/web#' \
 $D/gateway.conf
sec "config: example -> site values (diff)"; diff $D/gateway.conf.example $D/gateway.conf
sec "artefacts"; ls -la $D; md5sum $D/*; file $D/edgefusion_gateway
