# IMX6ULL: install the freshly built gateway into an eMMC app dir and start it. stdin-safe.
sec(){ echo; echo "################ $* ################"; }
APP=/root/edgefusion/gateway
sec "pre-check: nothing of ours running"; ps | grep -E "edgefusion_gateway|rtsp_test|monitor.sh" | grep -v grep; echo "(end)"
sec "install to eMMC app dir $APP (binary, config, web)"
mkdir -p $APP/config $APP/web $APP/recordings $APP/logs
cp /tmp/ef_envcheck/stage/edgefusion_gateway $APP/edgefusion_gateway && chmod 755 $APP/edgefusion_gateway
cp /tmp/ef_envcheck/stage/gateway.conf $APP/config/gateway.conf
cp /tmp/ef_envcheck/stage/index.html /tmp/ef_envcheck/stage/app.js /tmp/ef_envcheck/stage/style.css $APP/web/
md5sum $APP/edgefusion_gateway $APP/config/gateway.conf $APP/web/*; ls -la $APP $APP/web
sec "binary loads on the board? (-h prints usage)"
$APP/edgefusion_gateway -h </dev/null 2>&1; echo "[exit=$?]"
sec "start 15 s monitor sampler"
(setsid sh /tmp/ef_envcheck/monitor.sh /tmp/ef_envcheck/monitor.log </dev/null >/dev/null 2>&1 &)
sec "start gateway (README 6.1: setsid sh -c ... &)"
date
cd $APP && (setsid sh -c './edgefusion_gateway -path /root/edgefusion/gateway/config/gateway.conf > /root/edgefusion/gateway/stdout.log 2>&1' </dev/null >/dev/null 2>&1 &)
sleep 10
ps | grep edgefusion_gateway | grep -v grep
netstat -tln | grep -E ':8080|:8554|:9554'
sec "stdout/stderr log (first 60 lines)"; head -60 $APP/stdout.log
sec "app log tail"; tail -25 $APP/logs/gateway.log 2>&1
sec "/api/status (from the board itself)"; curl -s -m 5 http://127.0.0.1:8080/api/status; echo
sec "test source log tail"; tail -8 /tmp/ef_envcheck/rtsp_src.log
