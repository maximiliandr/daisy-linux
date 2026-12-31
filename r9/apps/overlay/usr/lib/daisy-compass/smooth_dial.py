# SPDX-License-Identifier: GPL-2.0-only
"""Fractional dial for GTK 3 without requiring the optional Python cairo bridge."""
import ctypes as ct
import math
from gi.repository import GdkPixbuf,GLib

LETTERS=('N','E','S','W')
P=ct.c_void_p
D=ct.c_double
I=ct.c_int
S=ct.c_char_p

def bind(lib,sym,result,*args):
    fn=getattr(lib,sym)
    fn.restype=result
    fn.argtypes=args
    return fn

c=ct.CDLL('libcairo.so.2')
g=ct.CDLL('libgdk-3.so.0')
pix=ct.CDLL('libgdk_pixbuf-2.0.so.0')
obj=ct.CDLL('libgobject-2.0.so.0')
surface=bind(c,'cairo_image_surface_create',P,I,I,I)
finish=bind(c,'cairo_surface_destroy',None,P)
flush=bind(c,'cairo_surface_flush',None,P)
create=bind(c,'cairo_create',P,P)
destroy=bind(c,'cairo_destroy',None,P)
status=bind(c,'cairo_status',I,P)
pdf=bind(g,'gdk_pixbuf_get_from_surface',P,P,I,I,I,I)
getpixels=bind(pix,'gdk_pixbuf_get_pixels',P,P)
stride=bind(pix,'gdk_pixbuf_get_rowstride',I,P)
length=bind(pix,'gdk_pixbuf_get_byte_length',ct.c_size_t,P)
alpha=bind(pix,'gdk_pixbuf_get_has_alpha',I,P)
unref=bind(obj,'g_object_unref',None,P)
for name,n in [('save',0),('restore',0),('translate',2),('scale',2),('rotate',1),('move_to',2),
               ('line_to',2),('set_line_width',1),('arc',5),('fill',0),('paint',0),('stroke',0),
               ('set_font_size',1),('set_source_rgb',3),('close_path',0)]:
    globals()[name]=bind(c,'cairo_'+name,None,P,*([D]*n))
font=bind(c,'cairo_select_font_face',None,P,S,I,I)
text=bind(c,'cairo_show_text',None,P,S)
extents=bind(c,'cairo_text_extents',None,P,S,ct.POINTER(D))
pattern=bind(c,'cairo_set_dash',None,P,ct.POINTER(D),I,D)
def color(cr,h):
    set_source_rgb(cr,((h>>16)&255)/255.,((h>>8)&255)/255.,(h&255)/255.)

def circle(cr,r,h):
    color(cr,h)
    arc(cr,0,0,r,0,math.tau)
    fill(cr)

def triangle(cr,h,x1,y1,x2,y2,x3,y3):
    color(cr,h)
    move_to(cr,x1,y1)
    line_to(cr,x2,y2)
    line_to(cr,x3,y3)
    close_path(cr)
    fill(cr)

def draw(cr,heading,warn,size):
    color(cr,0x091724)
    paint(cr)
    scale(cr,size/240,size/240)
    translate(cr,120.,120.)
    circle(cr,118.5,0x293F52)
    circle(cr,117.2,0x0D2031)
    circle(cr,75.5,0x274254)
    circle(cr,74.5,0x0D2031)
    hot=0xFFBE64 if warn else 0x60EBD3
    rot=math.radians(-(heading or 0.))
    save(cr)
    rotate(cr,rot)
    for n,w,r,h,col in ((72,1.2,111,4,0x587286),(24,1.6,109,8,0x7993A9),(8,2.1,107,12,0xC3D8E8)):
        color(cr,col)
        set_line_width(cr,h)
        dash=(D*2)(w,math.tau*r/n-w)
        pattern(cr,dash,2,w/2)
        arc(cr,0,0,r,0,math.tau)
        stroke(cr)
    if heading is not None:
        triangle(cr,hot,0,-68,-15,0,15,0)
        triangle(cr,0xCC8A3F if warn else 0x37B6A3,0,-68,0,0,15,0)
        triangle(cr,0x87A5C0,0,68,-15,0,15,0)
        triangle(cr,0x66849E,0,68,0,0,15,0)
    restore(cr)
    triangle(cr,0xEDF5FA,-6,-119,6,-119,0,-110)
    if heading is not None:
        font(cr,b'DejaVu Sans',0,1)
        set_font_size(cr,19)
        bounds=(D*6)()
        for i,s in enumerate(LETTERS):
            a=rot+i*math.pi/2
            word=s.encode('utf8')
            extents(cr,word,bounds)
            color(cr,hot if not i else 0xDFEBF4)
            move_to(cr,87*math.sin(a)-bounds[0]-bounds[2]/2,-87*math.cos(a)-bounds[1]-bounds[3]/2)
            text(cr,word)
    circle(cr,11,0xE2F0F9)
    circle(cr,8,0x0D2031)

def render(heading,warn,size):
    if not 32<=size<=1000:raise ValueError('dial size')
    img=surface(1,size,size)   # CAIRO_FORMAT_RGB24
    if not img:raise MemoryError()
    cr=None
    out=None
    try:
        cr=create(img)
        if not cr or status(cr):raise RuntimeError('dial context')
        draw(cr,heading,warn,size)
        if status(cr):raise RuntimeError('dial failed')
        flush(img)
        out=pdf(img,0,0,size,size)
        if not out:raise MemoryError()
        step=stride(out)
        n=length(out)
        a=bool(alpha(out))
        if not (size*(4 if a else 3)<=step<=4*size+4 and 0<n<=step*size):raise ValueError('pixbuf format')
        b=GLib.Bytes.new(ct.string_at(getpixels(out),n))
        return GdkPixbuf.Pixbuf.new_from_bytes(b,GdkPixbuf.Colorspace.RGB,a,8,size,size,step)
    finally:
        if out:unref(out)
        if cr:destroy(cr)
        finish(img)
