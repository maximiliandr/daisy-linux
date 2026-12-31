# SPDX-License-Identifier: GPL-2.0-only
"""Random-access rotation guide, always indexed by the measurement clock."""
from pathlib import Path
import zipfile

SECOND=1_000_000_000
STEP=10*SECOND
SLICE=SECOND//20
INTRO=3*SECOND
NAMES=('Flip forward','Roll sideways','Turn flat')
GRIP=('Hold the left and right sides','Hold the top and bottom','Keep the screen facing up')
CUES=(('Lift the USB end','USB end rising','Back facing up','Keep turning','Screen facing up'),
      ('Lift the right side','Right side rising','Back facing up','Keep turning','Screen facing up'),
      ('Turn clockwise','Top moves right','Top toward you','Keep turning','Back to the start'))
NEXT=('Next, roll sideways','Next, turn flat','Next, flip forward')
def cue(elapsed_ns):
    # Same .06/.94 holds and cue thresholds as motion.py, repeated at 30 s.
    step,within=divmod(min(max(elapsed_ns,0),6*STEP-1),STEP)
    axis=step%3
    index=max(12,min(188,within//SLICE))
    stage=sum(within>=t for t in (2250000000,4200000000,5900000000,7850000000))
    seconds=10-within//SECOND
    return step,axis,index,seconds,CUES[axis][stage]

class Frames:
    def __init__(self):
        self.source=zipfile.ZipFile(Path(__file__).with_name('motion-frames.zip'),'r')
        self.key=None
        self.last=None
        self.reset()
    def reset(self):
        self.stats=[dict(frames=0,delay_ms=None,longest_ms=0) for _ in range(6)]
        self.previous=None
        self.key=None
    def show(self,widget,scale,step,index,elapsed):
        from gi.repository import GdkPixbuf
        width,height=round(336*scale),round(312*scale)
        key=(step,index,width,height)
        if key!=self.key:
            blob=self.source.read(f'{step%3}-{index}.png')
            loader=GdkPixbuf.PixbufLoader.new_with_type('png')
            loader.set_size(width,height)
            loader.write(blob)
            loader.close()
            widget.set_from_pixbuf(loader.get_pixbuf())
            self.key=key
            if elapsed>=0:self.stats[step]['frames']+=1
        if elapsed>=0:
            stat=self.stats[step]
            if stat['delay_ms'] is None:stat['delay_ms']=round((elapsed-step*STEP)/1e6,1)
            if self.previous is not None:
                stat['longest_ms']=max(stat['longest_ms'],round((elapsed-self.previous)/1e6,1))
            self.previous=elapsed
    def close(self):
        self.source.close()
