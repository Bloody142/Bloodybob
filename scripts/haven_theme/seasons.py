"""Generate original seasonal geometry and PNG textures with stock Python."""
from math import *
from pathlib import Path
import random, struct, zlib

out = Path(__file__).resolve().parents[2] / "assets/haven_seasons"
out.mkdir(exist_ok=True)
rng = random.Random(386)
colors = "603C30 B47640 FF7622 FFBC34 C13313 211625 E9DCCA 787980 48883C 92CF42 FFA3C3 FFE4EA 35C9DA 147CA9 E4E7DB 304569 FACC54 88F8FF A6AFA7 439171 903019 CC5786 FFF4ED C4E48F 155445".split()
rgb = [tuple(bytes.fromhex(c)) for c in colors]

def png(name, size, pixel):
    def chunk(tag, b):
        return struct.pack(">I",len(b))+tag+b+struct.pack(">I",zlib.crc32(tag+b))
    data = b"".join(b"\0"+b"".join(bytes(pixel(x,y)) for x in range(size)) for y in range(size))
    (out/name).write_bytes(b"\x89PNG\r\n\x1a\n"+chunk(b"IHDR",struct.pack(">2I5B",size,size,8,6,0,0,0))+chunk(b"IDAT",zlib.compress(data))+chunk(b"IEND",b""))

png("palette.png",256,lambda x,y: (*rgb[min(24,x//32+8*(7-y//32))],255))

def particle(x,y):
    i=x//32+8*(y//32)
    a,b=(x%32-16)/15,(y%32-16)/15
    radius=hypot(a,b)
    if fall:
        edge=.68+.16*cos(5*atan2(a,-b))+.06*cos(15*atan2(a,-b))
        visible=radius<edge or (b>0 and abs(a)<.04)
        return (*rgb[2+i%3],255 if visible else 0)
    return (*rgb[10+i%2],245 if (a*1.6)**2+b*b<.86 and b>-.52-abs(a) else 0)

def ground(x,y):
    a=x*pi/128
    b=y*pi/128
    noise=sin(a*4+sin(b*3))*6+sin(b*8+a*3)*3+rng.uniform(-10,10)
    if name=='ocean':
        swell=sin(b*10+sin(a*3)+cos(b+a*2))
        noise=noise*.4+6*swell+18*max(0,swell)**12
    if fall and (x%37-17)**2+(y%31-15)**2<6:
        return (*rgb[2+(x//37+y//31)%3],255)
    return (*(max(0,min(255,int(v+noise))) for v in base),255)

for name,base in [('fall',(163,102,49)),('spring',(108,158,92)),('summer',(155,164,92)),('ocean',(16,87,135))]:
    fall=name=='fall'
    png(name+'.png',256,ground)
    if name in ('fall','spring'):
        png(name+'air.png',128,particle)

verts=[]
def face(c,a,b,d):
    u,v,w=[i-j for i,j in zip(b,a)]
    x,y,z=[i-j for i,j in zip(d,a)]
    n=(v*z-w*y,w*x-u*z,u*y-v*x)
    length=hypot(*n)
    if length<1e-10: return
    for p in (a,b,d):
        verts.append((p,tuple(i/length for i in n),(1,0,0,-1),((c%8+.5)/8,(c//8+.5)/8)))

def solid(c,x,y,z,rx,h,rz,top=1,n=10):
    def point(i,t):
        angle=i*tau/n
        k=top if t else 1
        return (x+rx*k*cos(angle),y+t*h,z+rz*k*sin(angle))
    for i in range(n):
        a,b,d,e=point(i,0),point(i+1,0),point(i,1),point(i+1,1)
        face(c,a,d,b); face(c,d,e,b)
        face(c,(x,y,z),a,b); face(c,(x,y+h,z),e,d)

def ball(c,x,y,z,r,h):
    for i in range(5):
        a,b=i*pi/5,(i+1)*pi/5
        k=max(.001,sin(a))
        solid(c,x,y-h*cos(a),z,r*k,h*(cos(a)-cos(b)),r*k,sin(b)/k,8)

def save(name):
    count=len(verts)
    assert 0<count<65536
    with (out/(name+'.mesh')).open('wb') as f:
        f.write(struct.pack('<4sii',b'HVM1',count,count))
        for col in zip(*verts):
            for row in col: f.write(struct.pack('<%df'%len(row),*row))
        f.write(struct.pack('<%di'%count,*range(count)))
    verts.clear()

def branch(c,a,b,r,t):
    # A tapered branch, with a second smaller ring at the tip.
    for i in range(6):
        def at(p,k,j):
            return p[0]+k*cos(j*tau/6),p[1],p[2]+k*sin(j*tau/6)
        u,v,w,q=at(a,r,i),at(a,r,i+1),at(b,t,i),at(b,t,i+1)
        face(c,u,w,v)
        face(c,w,q,v)

def foliage(x,y,z,r,colors):
    # Irregular overlapping crowns with brighter sun-facing leaf clusters.
    points=[]
    for j in range(4):
        row=[]
        for i in range(8):
            a=tau*(i+.33*(j%2))/8
            radius=r*sin(pi*j/3)*rng.uniform(.82,1.25)
            row.append((x+radius*cos(a),y-r*.85*cos(pi*j/3)+rng.uniform(-.1,.1)*radius,z+radius*sin(a)))
        points.append(row)
    for j in range(3):
        for i in range(8):
            a,b,d,e=points[j][i-1],points[j][i],points[j+1][i-1],points[j+1][i]
            face(rng.choice(colors[j:j+2]),a,d,b)
            face(rng.choice(colors[j:j+2]),d,e,b)

def tree(colors):
    branch(0,(0,-.12,0),(.05,.74,-.04),.064,.022)
    for i in range(13):
        a=i*2.4
        reach=.35-i*.015
        x,z=reach*cos(a),reach*sin(a)
        y=.53+i*.055
        branch(0,(.025,y*.49,0),(x,y,z),.026,.009)
        for k in range(3):
            foliage(x+rng.uniform(-.1,.1),y+k*.058,z+rng.uniform(-.09,.09),rng.uniform(.12,.22),colors)

tree([20,4,2,3]); save('maple')
tree([21,10,11,22]); save('sakura')
tree([8,23,11,22]); save('blossom')
tree([24,8,19,9]); save('green')

def palm(x,z,h):
    for i in range(9):
        branch(0 if i%2 else 1,(x+i*i*.002,h*i/9-.02,z),(x+(i+1)**2*.002,h*(i+1)/9,z),.047-i*.002,.044-i*.002)
    for i in range(11):
        a=i*tau/11
        for k in range(7):
            def frond(j,d):
                u=j/7
                w=.087*sin(u*pi)**.65*d
                return x+.162+cos(a)*u*.6-sin(a)*w,h+.21*sin(pi*u)-u*.22+.024*(i%4)-.03*abs(d),z+sin(a)*u*.6+cos(a)*w
            for sign in (-1,1):
                a1,b,d,e=frond(k,0),frond(k+1,0),frond(k,sign),frond(k+1,sign)
                for q in [(a1,b,d),(b,e,d)]:
                    face([8,9,19][i%3],*q)
                    face(24,*reversed(q))

def flowers(colors):
    for i in range(18):
        x,z=rng.uniform(-.43,.43),rng.uniform(-.32,.32)
        h=rng.uniform(.09,.24)
        for j in range(4):
            a=tau*j/4
            leaf=[(x-.025,0,z),(x+.025,0,z),(x+.1*cos(a),h*.84,z+.1*sin(a))]
            face(8,*leaf)
            face(19,*reversed(leaf))
        foliage(x,h,z,.047,colors)

flowers([20,4,3,2]); save('autumnbed')
flowers([21,10,11,22]); save('petalbed')
flowers([24,19,9,3]); save('tropicalbed')
palm(0,0,.91); save('palm')
for i in range(9):
    a=i*tau/9
    ball(2,.185*cos(a),.25,.185*sin(a),.17,.27)
solid(8,0,.45,0,.06,.18,.06,.5)
for side in [-1,1]:
    for x in [-.12,.12]:
        solid(5,x,.28,side*.305,.068,.115,.045,.04,4)
    for i in range(-3,4):
        solid(5,i*.048,.115+.009*i*i,side*(.29-.005*i*i),.04,.05,.05,1,4)
solid(7,-.34,0,.24,.18,.53,.08,1,4)
ball(7,-.34,.53,.24,.18,.14)
solid(6,-.34,.23,.16,.022,.34,.02,1,4)
solid(6,-.34,.42,.16,.11,.04,.02,1,4)
save('pumpkin')
solid(14,0,-.06,0,.56,.14,.48,1,32)
solid(12,0,.08,0,.51,.01,.43,1,32)
solid(1,.38,0,.23,.015,.47,.015)
solid(3,.38,.45,.23,.24,.13,.24,.01,12)
for i in range(7):
    solid(17,.26*cos(i*3),.092,.27*sin(i*3),.055,.004,.012,1,4)
palm(-.44,.15,.65)
for x in [.12,.29]:
    solid(6,x,.01,-.44,.081,.05,.17,1,4)
    for j in range(4):
        solid(13,x,.061,-.49+j*.036,.07,.002,.014,1,4)
save('pool')
for i in range(14):
    solid(2+i%3,rng.uniform(-.45,.45),.02+i*.001,rng.uniform(-.45,.45),.063,.01,.031,1,5)
save('litter')
# Six radial piers and a stepped skyline around a central spire.
solid(15,0,-.08,0,.52,.14,.52,1,36)
solid(17,0,.06,0,.5,.02,.5,1,36)
solid(14,0,.08,0,.48,.03,.48,1,36)
for i in range(18):
    a=tau*i/18
    d=.32 if i%3 else .47
    x,z=d*cos(a),d*sin(a)
    h=.16+.18*(i%3)
    solid(15,x,.09,z,.09,h,.09,.62,6)
    for level in range(1,5):
        d=.093-.006*level
        solid(13 if level%2 else 17,x,.09+level*h/5,z,d,.009,d,1,6)
    solid(17,x,.09+h,z,.06,.035,.06,1,6)
    solid(18,x,.125+h,z,.06,.13,.06,.1,6)
for i in range(32):
    a=tau*i/32
    solid(18,.52*cos(a),.04,.52*sin(a),.05,.08,.05,.86,6)
    solid(17,.52*cos(a),.12,.52*sin(a),.03,.01,.03,1,6)
solid(15,0,.1,0,.18,.81,.18,.45,8)
for i in range(10):
    solid(13,0,.13+i*.074,0,.185-i*.009,.019,.185-i*.009,1,8)
solid(17,0,.91,0,.08,.28,.08,0,8)
save('spire')
# Vertical, double-sided aperture with illuminated segments.
for i in range(48):
    def rim(j,r):
        return r*cos(j*tau/48),.54+r*sin(j*tau/48),0
    a,b,d,e=rim(i,.52),rim(i+1,.52),rim(i,.41),rim(i+1,.41)
    c=16 if i%6==0 else 15 if i%2 else 18
    for triangle in [(a,b,d),(b,e,d),(d,e,(0,.54,0))]:
        tint=c if triangle[0]!=d else (13 if i%6==0 else 12)
        face(tint,*triangle)
        face(tint,*reversed(triangle))
for i in range(8):
    a=tau*i/8
    ball(16,.49*cos(a),.54+.49*sin(a),0,.05,.05)
solid(15,0,0,0,.48,.14,.32,.8,8)
save('portal')
