"""Build three distinguishable local H.264 clips without external material."""
import subprocess
from pathlib import Path
base=Path("testdata/29")
base.mkdir(parents=True,exist_ok=True)
for name, color in (('A',(130,32,32)),('B',(28,38,135)),('C',(67,67,67))):
    target=base/(name+'.mp4')
    cmd=['ffmpeg','-hide_banner','-loglevel','error','-y','-f','rawvideo','-s','160x90','-r','5','-pix_fmt','rgb24','-i','-','-an','-c:v','libx264','-threads','1','-pix_fmt','yuv420p','-crf','16','-g','10','-bf','0','-map_metadata','-1','-movflags','+faststart',str(target)]
    with subprocess.Popen(cmd,stdin=subprocess.PIPE) as proc:
        for i in range(150):
            pixels=bytearray(bytes(color)*160*90)
            for row in range(71,75):
                start=3*(row*160+4+i%144)
                pixels[start:start+3*8]=bytes([235,235,235])*8
            proc.stdin.write(pixels)
        proc.stdin.close()
        assert proc.wait()==0
