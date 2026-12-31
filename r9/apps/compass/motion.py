"""A perspective 3D model of the handset, projected without external assets."""
from pathlib import Path
from functools import lru_cache
from PIL import Image,ImageDraw,ImageFont
import sys,subprocess,math,hashlib
import numpy as np

ROOT=Path(__file__).resolve().parent
OUT=ROOT/'local'
PI=math.pi
BG='#091724'
MAIN='#f0f7ff'
SUB='#c5d8e8'
TEAL='#5fead5'
HOT='#ff997b'
GOLD='#ffcb6d'
@lru_cache(None)
def font(size,bold):
    raise ValueError('This exporter only supports simple=True')
def rgb(v):return np.array(bytes.fromhex(v[1:]).hex() and list(bytes.fromhex(v[1:])),dtype=float)
def mix(a,b,r):return tuple((rgb(a)*(1-r)+rgb(b)*r).astype(int))
def axes(axis,t):
    c,s=math.cos(t),math.sin(t)
    if axis==0:return np.array([[1.,0,0],[0,c,-s],[0,s,c]])
    if axis==1:return np.array([[c,0,s],[0,1.,0],[-s,0,c]])
    return np.array([[c,-s,0],[s,c,0],[0,0,1.]])
def corner(x,y,z,w,h,r,n=8):
    pts=[]
    for i,(sx,sy) in enumerate(((1,1),(-1,1),(-1,-1),(1,-1))):
        for a in np.linspace(i*PI/2,(i+1)*PI/2,n):
            pts.append((x+sx*(w/2-r)+r*math.cos(a),y+sy*(h/2-r)+r*math.sin(a),z))
    return np.array(pts)
def circle(x,y,z,r,n=40):
    ar=np.linspace(0,2*PI,n,endpoint=False)
    return np.column_stack([x+r*np.cos(ar),y+r*np.sin(ar),np.full(n,z)])
def mesh():
    front=[];back=[]
    def f(shape,col):front.append((np.asarray(shape),col))
    def b(shape,col):back.append((np.asarray(shape),col))
    f(corner(0,0,4.5,70,147,8),'#06101c')
    f(corner(0,0.7,4.55,66.5,139.5,6.5),'#148196')
    f(corner(0,1,4.57,64,137,6),'#0c3a54')
    f(corner(0,67.4,4.6,34,7.3,3.1),'#051220')
    f(corner(0,66.7,4.62,14,1.6,.75),'#7494ac')
    f(circle(11,66.7,4.62,1.6),'#518cb1')
    f(circle(11,66.7,4.63,.8),'#122035')
    # A bright coral marker always identifies the earpiece edge.
    f(corner(0,58.6,4.6,30,3.9,1.9),HOT)
    f(circle(0,9,4.6,27),'#2e8796')
    f(circle(0,9,4.61,26.2),'#082637')
    for i in range(24):
        q=axes(2,i*PI/12)
        ticks=corner(0,23,0,1.3 if i%3 else 1.7,2.7 if i%3 else 5,.55,3)@q.T+[0,9,4.62]
        f(ticks,'#c4e1e7' if i%3==0 else '#5c9aaa')
    f([(0,28,4.66),(-5.9,9,4.66),(5.9,9,4.66)],HOT)
    f([(0,-10,4.66),(-5.9,9,4.66),(5.9,9,4.66)],'#b9e6eb')
    f(circle(0,9,4.7,3.3),'#f7ffff')
    f(circle(0,9,4.71,1.75),'#17334a')
    for i,h in enumerate((5,11,8,15,18,12,6,10,8)):
        f(corner(-20+i*5,-33,4.6,2.5,h,1.25,4),'#73e7d6')
    f(corner(0,-53,4.6,49,9,4.5),TEAL)
    f(corner(0,-63.5,4.6,17,1.6,.75),'#b8d0dd')
    b(corner(0,0,-4.5,70,147,8),'#c2cbd1')
    b(corner(0,0,-4.55,68,145,7),'#a4b3c3')
    for sy in [-1,1]:
        b(corner(0,sy*61,-4.58,68,1,.5,3),'#798d9e')
    b(corner(0,68,-4.59,31,3,1.5),HOT)
    b(circle(0,29,-4.6,8.3),'#d8e0e6')
    b(circle(0,29,-4.61,7.45),'#637891')
    b(circle(0,29,-4.62,6.8),'#a4b3c3')
    b(corner(23,48,-4.7,14,39,7),'#d3dbe4')
    b(corner(23,48,-5,12.4,37.4,6.2),'#122235')
    for y in [37,59]:
        b(circle(23,y,-5.1,5),'#40566c')
        b(circle(23,y,-5.15,3.8),'#0b1e37')
        b(circle(24,y+1,-5.2,1.55),'#5379a2')
        b(circle(22.6,y-1,-5.2,.72),'#bfd0ec')
    b(circle(23,48,-5.1,2.3),'#ffedc3')
    b(corner(0,-68,-4.6,23,2.6,1.25),GOLD)
    return front,back
FRONT,BACK=mesh()
rim1=corner(0,0,4.35,72,149,8.8,10)
rim2=corner(0,0,-4.35,72,149,8.8,10)
rim3=corner(0,0,0,72.8,149.8,9,10)
rings=[rim1,rim3,rim2]
def scene(axis,u,scale=1,preview=False,simple=False):
    # Camera looks down at the display from slightly right of the USB end.
    t=max(0,min(1,(u-.06)/.88))
    ang=-2*PI*(t-.64*math.sin(2*PI*t)/(2*PI))
    rot=axes(0,math.radians(-33))@axes(2,math.radians(-14))@axes(axis,ang)
    im=Image.new('RGB',(round(864*scale),round(1080*scale)),BG)
    d=ImageDraw.Draw(im)
    def pt(x,y):return (round(x*scale),round(y*scale))
    def box(x,y,w,h,r,c):d.rounded_rectangle((*pt(x,y),*pt(x+w,y+h)),round(r*scale),fill=c)
    def label(x,y,s,n,c=MAIN,bold=True,anchor='mm'):
        d.text(pt(x,y),s,fill=c,font=font(round(n*scale),bold),anchor=anchor)
    def line(xy,c,w=2):d.line([pt(x,y) for x,y in xy],fill=c,width=max(1,round(w*scale)),joint='curve')
    cx=432;cy=506
    def project(v):
        a=np.array(v)@rot.T
        k=3.48*scale/(1-a[...,2]/510)
        return np.stack((cx*scale+a[...,0]*k,cy*scale-a[...,1]*k),axis=-1)
    def polygon(q,col):d.polygon([tuple(t) for t in project(q)],fill=col)
    if not simple:
        for i in range(16):
            w=290-i*10
            d.ellipse((*pt(cx-w,782-(32-i)),*pt(cx+w,782+(32-i))),fill=mix(BG,'#030b14',i/20))
    # Guide for the rotation axis, continuing behind the handsets.
    if axis!=2:
        span=84 if axis==0 else 95
        for j in range(-span,span,6):
            p1=np.zeros(3); p2=np.zeros(3)
            p1[axis]=j;p2[axis]=j+3
            d.line(list(map(tuple,project([p1,p2]))),fill='#6c9caa',width=max(1,round(2*scale)))
    else:
        # Stationary clockwise track.
        pts=[]
        for a in np.linspace(.06*PI,1.9*PI,111):
            pts.append((cx+308*math.cos(a),cy+269*math.sin(a)))
        line(pts,'#418d92',4)
        for i in [4,59]:
            q=np.array(pts[i])
            v=q-np.array(pts[i-1]);v/=np.linalg.norm(v)
            normal=np.array([-v[1],v[0]])
            d.polygon([pt(*(q+v*17)),pt(*(q-v*15+normal*12)),pt(*(q-v*15-normal*12))],fill=TEAL)
    visible=[]
    for band in range(2):
        pts=rings[band]
        for i in range(len(pts)):
            j=(i+1)%len(pts)
            face=np.array([pts[i],rings[band+1][i],rings[band+1][j],pts[j]])
            center=face.mean(axis=0)
            normal=np.cross(face[1]-face[0],face[3]-face[0])
            normal=rot@normal/np.linalg.norm(normal)
            if normal@([0,0,510]-rot@center)<=0:continue
            v=float(normal@np.array([-.38,.65,.65]))
            col=mix('#354b60','#dbe7ed',max(0,min(1,.41+.54*v+.1*(1-band))))
            visible.append(((rot@center)[2],face,col))
    for _,face,col in sorted(visible,key=lambda v:v[0]):
        polygon(face,col)
    if (rot@np.array([0,-1,0]))[2]>.15:
        def port(x,w,h,c):
            a=corner(x,0,0,w,h,min(1.1,h*.45),5)
            polygon(np.c_[a[:,0],np.full(len(a),-75),a[:,1]],c)
        port(0,15,5.7,GOLD);port(0,11,3.6,'#142235')
        for j in range(5):
            for s in [-1,1]:port(s*(14+3*j),1.8,1.8,'#253346')
    # The glass and the back have their own surfaces, sharing a real 3D rim.
    view=rot[2,2]
    if abs(view)>.009:
        for p,col in (FRONT if view>0 else BACK):polygon(p,col)
    # The glowing points are the fixed ends of the axis to hold.
    if axis!=2:
        for sign in [-1,1]:
            q=np.zeros(3)
            q[axis]=sign*(39 if axis==0 else 78)
            x,y=project([q])[0]
            for rad,c in [(13,'#10232c'),(10,GOLD),(4,'#fff5d8')]:
                r=rad*scale
                d.ellipse((x-r,y-r,x+r,y+r),fill=c)
    return im
