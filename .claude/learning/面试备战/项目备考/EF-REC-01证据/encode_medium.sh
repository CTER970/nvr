#!/bin/sh
# medium-complexity clip: static grey background + light grid + one light box moving horizontally (like one object crossing a fixed camera view)
/usr/bin/ffmpeg -hide_banner -loglevel info -y -f lavfi -i "color=c=0x404040:s=1920x1080:r=15,drawgrid=w=160:h=160:t=2:c=0x707070,drawbox=x='mod(t*160,1700)':y=420:w=220:h=320:color=0xE0E0E0:t=fill,format=yuv420p" -t 30 -c:v libopenh264 -b:v 2M -g 15 -f h264 /tmp/ef_envcheck/medium1080.h264 </dev/null >/tmp/ef_envcheck/encode_medium.log 2>&1
