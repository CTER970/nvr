#!/bin/sh
# IMX6ULL: stream outage test (task 3.8): stop the test source for 60 s, restart it, watch whether recording recovers.
# Only this check's own helper process is killed. Writes its protocol to /tmp/ef_envcheck/interruption_test.txt.
OUT=/tmp/ef_envcheck/interruption_test.txt
APP=/root/edgefusion/gateway
sec(){ echo; echo "################ $* ################"; }
snap(){ echo "--- $1 (board time $(date +%T))"; curl -s -m 5 http://127.0.0.1:8080/api/status; echo; ls -la --full-time $APP/recordings | tail -3; }
SRC='python3 /tmp/ef_envcheck/rtsp_test_server.py /tmp/ef_envcheck/medium1080.h264 --bind 127.0.0.1 --port 9554 --path ch0 --fps 15 </dev/null >/tmp/ef_envcheck/rtsp_src_medium2.log 2>&1'
N0=$(wc -l < $APP/logs/gateway.log)
S0=$(wc -l < $APP/stdout.log)
{
sec "before"; snap "before"
sec "T0: stop the test source"
for p in /proc/[0-9]*; do if grep -q rtsp_test_server "$p/cmdline" 2>/dev/null; then kill ${p#/proc/}; fi; done
echo "source stopped at $(date +%T)"
sleep 6;  snap "outage +6s"
sleep 24; snap "outage +30s"
sleep 30; snap "outage +60s"
sec "T0+60: restart the test source"
(setsid sh -c "$SRC" >/dev/null 2>&1 &)
echo "source restarted at $(date +%T)"; sleep 2; netstat -tln | grep 9554
sleep 10; snap "restart +10s"
sleep 30; snap "restart +40s"
sleep 40; snap "restart +80s"
sleep 60; snap "restart +140s"
sec "gateway log lines since T0"; tail -n +$((N0+1)) $APP/logs/gateway.log
sec "new stdout/stderr lines since T0"; tail -n +$((S0+1)) $APP/stdout.log
echo "### end $(date +%T)"
} > $OUT 2>&1
