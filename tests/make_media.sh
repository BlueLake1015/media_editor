#!/usr/bin/env bash
# make_media.sh <directory> <ffmpeg>: generates the test clips.
# The brightness of most clips tells the number of the frame: 16 + number % 200.
set -euo pipefail
dir=$1 ffmpeg=$2
version=12
[ -f "$dir/done-$version" ] && exit 0
rm -rf "$dir" && mkdir -p "$dir/umlaut äöü 100%" && cd "$dir"
ff() { "$ffmpeg" -nostdin -hide_banner -loglevel error -y "$@"; }
count() { echo "color=gray:s=$1:r=$2:d=$3,format=yuv420p,geq=lum='16+mod(N+$4,200)':cb=128:cr=128"; }
x264=(-c:v libx264 -preset veryfast -crf 12 -g 25 -bf 2)

ff -f lavfi -i "$(count 320x180 25 4 0)" -f lavfi -i "sine=440:r=44100:d=4" "${x264[@]}" -c:a aac -ac 2 -metadata title="Test clip" a.mp4 &
ff -f lavfi -i "$(count 320x180 25 2 100)" -f lavfi -i "sine=880:r=44100:d=2" "${x264[@]}" -c:a aac -ac 2 b.mp4 &
# Differs from a.mp4 in everything
ff -f lavfi -i "$(count 640x480 30 2 150)" -f lavfi -i "sine=660:r=48000:d=2" -c:v mpeg2video -q:v 2 -c:a mp2 -ac 1 c.mkv &
ff -f lavfi -i "$(count 200x300 24 2 50)" -an -c:v libvpx -b:v 2M silent.webm &
# Four colours: red, green / blue, white
ff -f lavfi -i "color=red:s=160x90:d=1,format=gbrp[a];color=lime:s=160x90:d=1,format=gbrp[b];color=blue:s=160x90:d=1,format=gbrp[c];color=white:s=160x90:d=1,format=gbrp[d];[a][b]hstack[t];[c][d]hstack[u];[t][u]vstack,scale=out_color_matrix=smpte170m,format=yuv444p" -c:v ffv1 colours.mkv &
ff -f lavfi -i "color=magenta:s=64x32,format=rgba" -frames:v 1 logo.png &
ff -f lavfi -i "color=black:s=320x180:r=25:d=1,format=yuv420p" -c:v ffv1 black.mkv &
# White flash and beep in the first tenth of every second
ff -f lavfi -i "color=black:s=160x120:r=25:d=6,format=yuv420p,geq=lum='if(lt(mod(T,1),0.1),235,16)':cb=128:cr=128" \
   -f lavfi -i "aevalsrc='if(lt(mod(t,1),0.1),0.8*sin(2*PI*1000*t),0)':s=48000:d=6" "${x264[@]}" -c:a aac flash.mp4 &
ff -f lavfi -i "testsrc2=s=1280x720:r=50:d=20" -f lavfi -i "sine=300:d=20" -c:v libx264 -preset ultrafast -c:a aac long.mp4 &
ff -f lavfi -i "testsrc2=s=640x360:r=25:d=6" -c:v libx264 -preset ultrafast -crf 10 detail.mp4 &
ff -f lavfi -i "sine=440:r=96000:d=2,aformat=channel_layouts=5.1" -c:a flac -sample_fmt s32 surround.flac &
ff -f lavfi -i "sine=440:r=44100:d=3" song.mp3 &
# FFmpeg's AAC encoder can hang when sound begins after silence
ff -f lavfi -i "aevalsrc='if(lt(mod(t,1),0.1),0.5*sin(2*PI*1000*t),0)':s=48000,atrim=0.1:4.1,asetpts=PTS-STARTPTS" beeps.wav &
ff -f lavfi -i "color=orange:s=200x200" -frames:v 1 picture.jpg &
ff -f lavfi -i "testsrc2=s=720x576:r=25:d=2,setsar=64/45" -c:v mpeg2video -q:v 3 anamorphic.mpg &
# A white bar that moves 8 pixels per field: with both fields in one picture its edges are combs
ff -f lavfi -i "color=black:s=720x576:r=50:d=2,format=yuv420p,geq=lum='if(between(X-8*N,40,120),235,16)':cb=128:cr=128,tinterlace=interleave_top,setfield=tff,setsar=16/15" \
   -flags +ildct+ilme -c:v mpeg2video -q:v 2 interlaced.mpg &
ff -f lavfi -i "color=gray:s=320x180:r=25:d=1,format=yuv420p10le" -c:v libx265 -x265-params log-level=error:colorprim=bt2020:transfer=smpte2084:colormatrix=bt2020nc:hdr10=1:max-cll=1000,400:master-display="G(13250,34500)B(7500,3000)R(34000,16000)WP(15635,16450)L(10000000,1)" hdr.mkv &
printf '1\n00:00:00,500 --> 00:00:01,500\nHello <i>world</i>\n\n2\n00:00:02,000 --> 00:00:03,000\nZweite Zeile: äöü\n' > text.srt
# In Windows-1252, and with a last line without an end
printf '1\n00:00:00,500 --> 00:00:01,500\n\344\366\374 5 \200\n' > old.srt
text() { printf '1\n00:00:00,500 --> 00:00:01,500\n%s\n' "$1" | iconv -f UTF-8 -t "$2"; }
text 'Привет, мир' CP1251 > cyrillic.srt
text '表示ソフト' CP932 > japanese.srt # its second bytes are backslashes
text '谢谢' GBK > chinese.srt           # looks like UTF-8
printf '{10}{30}First\n{35}{45}Second\n{50}{}Last\n' > endless.sub
wait
cp a.mp4 "umlaut äöü 100%/clip #1.mp4"
ff -i song.mp3 -i picture.jpg -map 0 -map 1 -c copy -disposition:v attached_pic -metadata title=Song cover.mp3
for n in 1 2 20 50 100 150; do ff -i detail.mp4 -frames:v $n -c copy short$n.mkv; done
# Turned by 90 degrees like the video of a phone: red, green / blue, white becomes blue, red / white, green
ff -i colours.mkv -c:v libx264 -qp 0 -pix_fmt yuv444p flat.mp4
ff -display_rotation -90 -i flat.mp4 -c copy turned.mp4
# Two audio tracks, subtitles and chapters
printf ';FFMETADATA1\n[CHAPTER]\nTIMEBASE=1/1000\nSTART=0\nEND=2000\ntitle=One\n[CHAPTER]\nTIMEBASE=1/1000\nSTART=2000\nEND=4000\ntitle=Two\n' > chapters.txt
ff -i a.mp4 -i text.srt -i chapters.txt -map 0:v -map 0:a -map 0:a -map 1 -map_metadata 2 -c copy -c:a:1 ac3 -metadata:s:a:0 language=eng -metadata:s:a:1 language=ger -metadata:s:s language=ger tracks.mkv
# Pictures with changing distance
ff -i a.mp4 -an -vf "select='not(mod(n,3))+lt(n,50)',setpts=PTS" -fps_mode vfr -c:v libx264 -crf 12 variable.mp4
# Files that leave something out or tell nonsense: how long pictures are shown, their times, their colours
ff -i a.mp4 -an -c copy -bsf:v setts=duration=1 undated.mkv
ff -i a.mp4 -an -c:v vc2 -b:v 40M -f dirac untimed.drc
ff -i colours.mkv -vf zscale=min=170m:m=ycgco -c:v libx264 -qp 0 -pix_fmt yuv444p ycgco.mp4
ff -i colours.mkv -c:v prores -frames:v 1 reserved.mov
ff -i a.mp4 -an -frames:v 1 -vf negate -c:v pbm blackwhite.pbm
ff -i a.mp4 -an -frames:v 1 -vf format=gbrpf32le -c:v exr float.exr
frame=$(LC_ALL=C grep -abo icpf reserved.mov | head -1 | cut -d: -f1)
printf '\3\3' | dd of=reserved.mov bs=1 seek=$((frame + 18)) conv=notrunc status=none
printf ';FFMETADATA1\n[CHAPTER]\nTIMEBASE=1/1\nSTART=0\nEND=10\ntitle=One\n[CHAPTER]\nTIMEBASE=1/1\nSTART=10\nEND=20\ntitle=Two\n' > long.txt
ff -i long.mp4 -i long.txt -map_metadata 1 -c copy chapters.mp4
ff -i a.mp4 -map 0 -c copy live.ts # is sent again and again by the server in test_app
# Music of a C64, which never ends: a program that starts a tone
{ printf 'PSID\0\2\0\174\0\0\020\0\020\031\0\1\0\1\0\0\0\0'; head -c 102 /dev/zero; printf '\0\020'
  printf '\251\017\215\030\324\251\0\215\005\324\251\360\215\006\324\251\034\215\001\324\251\021\215\004\324\140\140'; } > endless.sid
# Notes: A4 for a second, then half as fast, a second of silence and A5 for a second. A square wave plays.
{ printf 'MThd\0\0\0\6\0\0\0\1\1\340MTrk\0\0\0\050'
  printf '\0\377\121\3\7\241\040\0\300\120\0\220\105\144\207\100\200\105\0\0\377\121\3\017\102\100\203\140\220\121\144\203\140\200\121\0\0\377\057\0'; } > notes.mid
{ printf 'RIFF\112\0\0\0RMIDdata\076\0\0\0'; cat notes.mid; } > notes.rmi
head -c 30 notes.mid > damaged.mid
head -c 30000 /dev/urandom > broken.mp4
zip -q0 archive.zip a.mp4 b.mp4
printf '#EXTM3U\na.mp4\nb.mp4\n' > list.m3u
touch "done-$version"
