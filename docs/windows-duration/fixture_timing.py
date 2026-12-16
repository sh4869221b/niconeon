"""Compare standard synthetic MP4 files without playing or changing them."""
from pathlib import Path
import subprocess,json,hashlib,struct,sys
from fractions import Fraction

def inspect(p):
    b=p.read_bytes()
    result=json.loads(subprocess.check_output(['ffprobe','-v','error','-select_streams','v:0','-show_entries',
          'stream=width,height,nb_frames,duration,has_b_frames,time_base,start_time:packet=pts,dts,size,data_hash',
          '-show_data_hash','sha256','-of','json',str(p)]))
    stream,packets=result['streams'][0],result['packets']
    assert stream['time_base']=='1/15360' and stream['nb_frames']=='960' and len(packets)==960
    def mp4box(kind):
        pos=b.find(kind)
        if pos<0:return None
        assert b.count(kind)==1
        return b[pos+4:pos+struct.unpack_from('>I',b,pos-4)[0]-4]
    edit=mp4box(b'elst')
    ctts=mp4box(b'ctts')
    assert edit[0]==0 and struct.unpack_from('>I',edit,4)[0]==1
    first=struct.unpack_from('>i',ctts,12)[0] if ctts else None
    offset=struct.unpack_from('>i',edit,12)[0]
    return dict(filename=p.name,sha256=hashlib.sha256(b).hexdigest(),stream=stream,first_composition_offset_ticks=first,
                ctts_version=ctts[0] if ctts else None,edit_media_time_ticks=offset,
                edit_media_time_ms=float(Fraction(offset)*Fraction(stream['time_base'])*1000),
                h264_packet_sha256=subprocess.check_output(['ffmpeg','-v','error','-i',str(p),'-c','copy','-f','hash','-'],text=True).strip().split('=')[-1]),packets

def compare(repo):
    a,original=inspect(repo/'testdata/silent.mp4')
    b,signed=inspect(repo/'testdata/29/signed-offsets.mp4')
    c,base=inspect(repo/'testdata/29/no-reorder.mp4')
    assert a['h264_packet_sha256']==b['h264_packet_sha256'] and a['sha256']!=b['sha256']
    for x,y in zip(original,signed):
        for field in ('pts','size','data_hash'):
            assert x[field]==y[field] and str(x[field])
    return dict(details=[a,b,c],identical_packets_equal_pts_and_lengths=len(original),
                signed_minus_original_dts_ticks=sorted(set(y['dts']-x['dts'] for x,y in zip(original,signed))))
if __name__=='__main__':
    print(json.dumps(compare(Path(sys.argv[1])),indent=2))
