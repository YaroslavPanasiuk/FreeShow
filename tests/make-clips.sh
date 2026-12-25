#!/usr/bin/env bash
# Test clips, 50 fps, seamless 20 s loops (1000 frames; ProRes 10 s). Each shows a readable frame number, a 12-bit
# barcode of the frame index (top-left, least significant bit first, after a white guard block), a clip letter and
# steady sideways motion. Usage: bash tests/make-clips.sh <folder>
set -eu
out="$1"; mkdir -p "$out"; cd "$out"
FONT="C\\:/Windows/Fonts/arialbd.ttf"
filt(){ # width height letter hue
  local w=$1 h=$2 b=$(( $1 / 40 )) s k
  s="scroll=horizontal=0.002,hue=h=$4,noise=alls=7:allf=t,drawbox=x=0:y=0:w=$((b*15)):h=$((b*2)):color=black:t=fill,drawbox=x=$((b/2)):y=$((b/2)):w=$b:h=$b:color=white:t=fill"
  for k in 0 1 2 3 4 5 6 7 8 9 10 11; do
    s="$s,drawbox=x=$((b/2+b*(k+1))):y=$((b/2)):w=$b:h=$b:color=white:t=fill:enable='mod(floor(n/$((1<<k))),2)'"
  done
  echo "$s,drawtext=fontfile='$FONT':text='$3 %{eif\\:n\\:d\\:4}':fontsize=$((h/6)):fontcolor=white:borderw=$((h/180)):bordercolor=black:x=(w-tw)/2:y=h*0.72"
}
run(){ echo "+ ffmpeg $*" >> commands.log; ffmpeg -hide_banner -v error -y "$@"; }
src(){ echo "smptehdbars=s=$1x$2:r=50:d=$3"; }
H264="-c:v libx264 -preset veryfast -pix_fmt yuv420p -g 50 -bf 2 -movflags +faststart"
: > commands.log
run -f lavfi -i "$(src 1920 1080 20)" -vf "$(filt 1920 1080 A 0)" $H264 -b:v 20M -maxrate 30M -bufsize 30M h264_1080p50_A.mp4
run -f lavfi -i "$(src 1920 1080 20)" -vf "$(filt 1920 1080 B 120)" $H264 -b:v 20M -maxrate 30M -bufsize 30M h264_1080p50_B.mp4
run -f lavfi -i "gradients=s=1920x1080:r=50:d=20:speed=0.01:c0=0x102040:c1=0x4060a0:c2=0x203070:n=3" -vf "noise=alls=6:allf=t" $H264 -b:v 20M -maxrate 30M -bufsize 30M motion_bg_1080p50.mp4
run -f lavfi -i "$(src 1920 1080 10)" -vf "$(filt 1920 1080 P 60),format=yuva444p10le,geq=lum='lum(X,Y)':cb='cb(X,Y)':cr='cr(X,Y)':a='if(gt(Y,H/2),1023,512)'" -c:v prores_ks -profile:v 4444 -alpha_bits 16 prores4444_1080p50_alpha.mov
run -f lavfi -i "$(src 3840 2160 20)" -vf "$(filt 3840 2160 K 0)" $H264 -b:v 45M -maxrate 50M -bufsize 50M h264_2160p50.mp4
run -f lavfi -i "$(src 3840 2160 20)" -vf "$(filt 3840 2160 H 200)" -c:v libx265 -preset ultrafast -pix_fmt yuv420p -x265-params "log-level=error:keyint=50" -b:v 35M -tag:v hvc1 -movflags +faststart hevc_2160p50.mp4
echo done
