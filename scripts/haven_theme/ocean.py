"""Original Haven ocean platform, iris mechanism and animated aperture."""
from math import cos, sin, tau, hypot, atan2, pi
from pathlib import Path
import struct
import zlib
import random

out = Path(__file__).resolve().parents[2] / "assets/haven_seasons"
rng = random.Random(217)
palette = [bytes.fromhex(c) for c in
           "182334 334455 677680 9EACB2 D9DED8 BB7436 FFE9A1 51DCFF 156492 061022 ECA648 99F6FF".split()]

def image(name, n, pixel, *, alpha=False):
    def chunk(tag, b):
        return struct.pack(">I",len(b))+tag+b+struct.pack(">I",zlib.crc32(tag+b))
    suffix = b"" if alpha else b"\xff"
    data = b"".join(b"\0"+b"".join(pixel(x,y)+suffix for x in range(n)) for y in range(n))
    (out/name).write_bytes(b"\x89PNG\r\n\x1a\n"+chunk(b"IHDR",struct.pack(">2I5B",n,n,8,6,0,0,0))+chunk(b"IDAT",zlib.compress(data))+chunk(b"IEND",b""))

def deck(x,y):
    a,b=x-512,y-512
    r=hypot(a,b)
    angle=atan2(a,b)/tau
    i=1+(x//32+y//32)%2
    if x%32<2 or y%32<2: i=1
    if min(x%32,y%32)==3: i=3
    if (x%32-7)**2+(y%32-7)**2 < 3: i=0
    if r%118<18:
        i=0 if r%118<4 else 3 if r%118<12 else 1
        if 5<r%118<9 and angle*96%1<.76: i=7
        if angle*72%1<.06: i=5
    if abs(sin(angle*tau*4))*r<6: i=1
    if max(abs(a),abs(b))>494: i=1 if max(abs(a),abs(b))%9<7 else 10
    if 13<x%32<19 and 4<y%32<7: i=0
    if x%64 in (24,25) and 14<y%64<28: i=7
    k=rng.randrange(-7,8)
    return bytes(max(0,min(255,c+k)) for c in palette[i])

def shimmer(x,y):
    # Distort two crossing wave fields. Narrow crests catch the light,
    # while the troughs leave a clear view through the aperture.
    a,b=x-256,y-256
    r=hypot(a,b)/251
    u=.078*a+1.6*sin(.049*b)+.52*cos(.113*a+.095*b)
    v=.094*b+1.3*cos(.038*a)+.43*sin(.147*b-.065*a)
    f=sin(u+.73*cos(v*1.3))+cos(v+.62*sin(u*1.6))
    crest=1/(1+56*f*f)
    swell=.5+.25*sin(.47*u+.21*v)+.25*cos(.53*v-.36*u)
    edge=min(1,r)**9
    light=min(1,crest*(.38+.62*swell)+.64*edge)
    return bytes((int(9+209*light),int(94+64*swell+95*light),
                  int(172+40*swell+43*light),int(78+42*swell+126*light)))

# A 4x4 atlas. Leave a gutter around each panel for mip filtering.
def alloy(x,y):
    i=x//256+4*(3-y//256)
    i=i%12
    u,v=x%256,y%256
    if i in (6,7,10,11):
        return palette[i]
    if i in (0,8):
        # Dark glazing, subdivided windows and warm interior lights.
        light=(u//12*3+v//32*7)%11
        if u%12<2 or v%32<5:
            return palette[0]
        if v%32 in (5,6,7):
            return palette[2]
        if v%32<23 and light in (0,2,4,8):
            return palette[6 if light==2 else 11]
        return bytes((12+v%32,35+v%32,55+v%32))
    # Panel lines, brushed edges, access hatches and recessed vents.
    base=palette[i]
    m=u%64
    n=v%64
    k=((x//64*5+y//64*3)%23)-12+rng.randrange(-7,8)
    if min(m,n)<3:
        return palette[0]
    if min(m,n)<6:
        k+=19
    if max(m,n)>59:
        k-=28
    if (u//64+v//64)%4==1 and 14<m<48 and 20<n<44:
        return palette[1 if n%6<3 else 0]
    if m in (9,10,54,55) and n in (9,10,54,55):
        return palette[0]
    if v%128<6 and 14<m<43:
        return palette[5]
    return bytes(max(0,min(255,c+k)) for c in base)
image('alloy.png',1024,alloy)
image('deck.png',1024,deck)
image('horizon.png',512,shimmer,alpha=True)
vertices=[]
def tri(c,a,b,d,uv=None):
    u,v,w=[i-j for i,j in zip(b,a)]
    x,y,z=[i-j for i,j in zip(d,a)]
    n=(v*z-w*y,w*x-u*z,u*y-v*x)
    length=hypot(*n)
    if length<1e-10: return
    for j,p in enumerate((a,b,d)):
        vertices.append((p,tuple(i/length for i in n),(1,0,0,-1),uv[j] if uv else ((c%4+.5)/4,(c//4+.5)/4)))

def quad(c,a,b,d,e):
    tri(c,a,b,d)
    tri(c,a,d,e)

def save(name):
    count=len(vertices)
    assert 0<count<65536,(name,count)
    with (out/(name+'.mesh')).open('wb') as f:
        f.write(struct.pack('<4sii',b'HVM1',count,count))
        for col in zip(*vertices):
            for row in col: f.write(struct.pack('<%df'%len(row),*row))
        f.write(struct.pack('<%di'%count,*range(count)))
    vertices.clear()

# A single waterfront district, instanced once per side of the square grid.
# Distances are fractions of the buildable width. The inner edge is z=0.5.
def terrace(outline,y,h,roof,wall,bevel=.002):
    cx=sum(x for x,z in outline)/len(outline)
    cz=sum(z for x,z in outline)/len(outline)
    def inset(p):
        x,z=p
        d=max(.00001,hypot(x-cx,z-cz))
        return x+(cx-x)*bevel/d,y+h,z+(cz-z)*bevel/d
    ex=max(abs(x-cx) for x,z in outline)
    ez=max(abs(z-cz) for x,z in outline)
    def roof_uv(p):
        return ((roof%4+.5+.46*(p[0]-cx)/ex)/4,(roof//4+.5+.46*(p[2]-cz)/ez)/4)
    for i,p in enumerate(outline):
        q=outline[i-1]
        a,b=(p[0],y,p[1]),(q[0],y,q[1])
        d,e=inset(p),inset(q)
        width=min(.91,hypot(p[0]-q[0],p[1]-q[1])*10)
        height=min(.90,h*28)
        ta,tb,te,td=[((wall%4+.04+u*width)/4,(wall//4+.04+v*height)/4)
                     for u,v in [(0,0),(1,0),(1,1),(0,1)]]
        tri(wall,a,b,e,[ta,tb,te])
        tri(wall,a,e,d,[ta,te,td])
        middle=(cx,y+h,cz)
        tri(roof,middle,d,e,[roof_uv(middle),roof_uv(d),roof_uv(e)])

def block(x,z,w,d,y,h,roof,wall):
    a,b=w/2,d/2
    k=min(a,b)*.33
    pts=[(-a,-b+k),(-a+k,-b),(a-k,-b),(a,-b+k),(a,b-k),(a-k,b),(-a+k,b),(-a,b-k)]
    terrace([(x+u,z+v) for u,v in pts],y,h,roof,wall,min(.002,h*.4))

# Continuous seawall, projecting hangars, recessed harbours and six docking fingers.
terrace([(-.499,.499),(.499,.499),(.55,.55),(.41,.613),(-.41,.613),(-.55,.55)],-.038,.038,2,0)
for side in [-1,1]:
    def wing(x,z,w,d,y,h,roof,wall):
        block(side*x,z,w,d,y,h,roof,wall)
    wing(.292,.618,.28,.186,-.025,.028,1,0)
    wing(.29,.622,.264,.17,.003,.004,3,8)
    wing(.295,.637,.225,.124,.007,.004,1,2)
    wing(.345,.683,.084,.162,-.022,.035,2,0)
    wing(.345,.691,.068,.134,.013,.003,0,4)
    for k in range(3):
        x=.07+k*.025
        wing(x,.735,.019,.17-k*.023,-.01,.016,2,0)
        wing(x,.735,.003,.15-k*.023,.006,.001,7,8)
    for k in range(9):
        x=.026+k*.053
        wing(x,.516,.051,.028,0,.003,3 if k%3 else 2,1)
        wing(x,.509,.032,.002,.003,.001,7 if k%3 else 5,0)
    # Buttressed, terraced waterfront buildings. Window bands are recessed.
    for x,z,w,d,n in [(.436,.554,.061,.046,2),(.235,.63,.104,.065,5),
                      (.309,.598,.045,.112,4),(.38,.614,.062,.086,3),
                      (.151,.562,.098,.048,2),(.218,.55,.033,.036,3)]:
        # Sloped facades and offset penthouses break up the skyline.
        n+=int(side>0 and x<.3)
        y=.012
        for level in range(n):
            wing(x,z,w,d,y,.007,1,8 if level%2 else 0)
            wing(x,z,w+.004,d+.004,y+.007,.004,3,4)
            wing(x,z,w*.84,.002,y+.003,.002,11,7)
            x+=side*.0013
            w*=.87 if side>0 else .96
            d*=.91
            y+=.011
        wing(x,z,w*.84,d*.84,y,.005,2,1)
        wing(x,z,w*.60,d*.57,y+.005,.002,8,0)
        for k in [-1,1]:
            wing(x+k*w*.38,z,w*.09,d*.86,y+.004,.006,4,3)
    for k in range(8):
        wing(.324+.006*k,.711,.002,.06,.016,.001,10 if k in (0,7) else 2,1)
    for k in range(12):
        wing(.175+.013*k,.697,.009,.009,.011,.003,6 if k%4==0 else 3,1)
# A broad stepped central pier with a glazed atrium, no needle towers.
block(0,.622,.19,.205,-.03,.036,2,0)
block(0,.63,.161,.151,.006,.004,1,7)
for k in range(5):
    block(0,.616,.14-k*.014,.117-k*.009,.01+k*.011,.006,8,0)
    block(0,.616,.146-k*.014,.121-k*.009,.016+k*.011,.005,3,4)
block(0,.618,.071,.062,.065,.012,8,1)
for k in range(-3,4):
    block(k*.01,.618,.002,.056,.077,.001,4,2)
for side in [-1,1]:
    # Shuttle bays, roof machinery, airlocks, communications fins and skybridges.
    for j in range(4):
        x=side*(.4-j*.018)
        block(x,.645,.014,.048,.013,.012+(j%2)*.007,2,1)
        block(x,.645,.009,.039,.025+(j%2)*.007,.002,0,8)
        block(x,.631,.006,.008,.027+(j%2)*.007,.003,6,5)
    for z in (.584,.645):
        block(side*.139,z,.155,.014,.026,.008,2,8)
        block(side*.139,z,.143,.003,.034,.001,7,0)
        for k in range(3):
            block(side*(.091+.039*k),z,.009,.018,.002,.025,1,3)
    for k in range(6):
        block(side*(.05+k*.006),.608,.004,.08,.037,.019+.003*k,4,2)
    for j in range(7):
        block(side*(.255+j*.028),.526,.018,.018,.004,.005,1,2)
        block(side*(.255+j*.028),.526,.014,.014,.009,.002,8,2)
    block(side*.528,.49,.048,.042,.001,.012,1,2)
    block(side*.528,.49,.032,.028,.013,.005,3,5)
    for k in range(5):
        block(side*.528,.48+k*.004,.028,.002,.018,.001,0,1)
save('piers')

# Vertical ring, local forward toward the viewer (-Z).
def sector(c,a,b,r,s,z,t):
    def p(i,r,d): return sin(i)*r,cos(i)*r,d
    A,B,C,D=[p(i,j,z) for i,j in [(a,r),(a,s),(b,s),(b,r)]]
    E,F,G,H=[p(i,j,t) for i,j in [(a,r),(a,s),(b,s),(b,r)]]
    for q in [(A,B,C,D),(H,G,F,E),(B,F,G,C),(D,H,E,A),(A,E,F,B),(C,G,H,D)]:
        quad(c,*q)

def band(c,r,s,z,t,n=80):
    for i in range(n):
        sector(c,i*tau/n,(i+1)*tau/n,r,s,z,t)

band(1,.38,.50,-.024,.055)
band(3,.49,.51,-.043,.046)
band(3,.371,.384,-.044,.045)
band(8,.365,.372,-.043,.04)
for i in range(72):
    a=i*tau/72
    sector(2+i%2,a,a+.077,.463,.488,-.047,-.024)
    sector(7,a,a+.057,.476,.484,-.051,-.047)
    sector(4,a,a+.022,.493,.502,-.049,-.043)

def prism(c,angle,outline,front,back):
    # Convex inserts in tangent/radius coordinates, rotated onto each socket.
    def at(x,y,z):
        return x*cos(angle)+y*sin(angle),y*cos(angle)-x*sin(angle),z
    face=[at(x,y,front) for x,y in outline]
    rear=[at(x,y,back) for x,y in outline]
    for j in range(2,len(face)):
        tri(c,face[0],face[j],face[j-1])
        tri(c,rear[0],rear[j-1],rear[j])
    for j in range(len(face)):
        quad(c,face[j-1],face[j],rear[j],rear[j-1])

def bevel(c,a,width,tip,shoulder,cap,z):
    prism(c,a,[(0,tip),(width,shoulder),(.78*width,cap),
               (-.78*width,cap),(-width,shoulder)],z,z+.007)

# Leave the bottom two positions clear of the pedestal (see MountGate).
for i in range(-3,4):
    a=i*tau/9
    sector(1,a-.118,a+.118,.454,.54,-.061,.05)
    bevel(3,a,.097,.385,.487,.549,-.067)
    bevel(0,a,.088,.395,.489,.542,-.074)
    bevel(8,a,.069,.409,.492,.531,-.081)
    bevel(1,a,.060,.42,.494,.526,-.088)
    for side in (-1,1):
        for j in range(3):
            k=a+side*(.128+j*.025)
            sector(4,k-.008,k+.008,.494-j*.009,.536-j*.009,-.082,-.063)
# Stepped landing with swept side buttresses and recessed light strips.
for j in range(4):
    block(0,.026*j,1.08-.092*j,.55-.077*j,-.574+j*.031,.027,3,1)
    block(0,.026*j,1.05-.092*j,.54-.077*j,-.547+j*.031,.004,0,7)
for side in (-1,1):
    for j in range(3):
        x=side*(.31+.054*j)
        h=.161-.034*j
        block(x,.04,.055,.27-.03*j,-.53,h,4,2)
        block(x,.04,.044,.26-.03*j,-.53+h,.009,7,0)
    for j in range(5):
        block(side*(.10+j*.032),-.194,.017,.058,-.516,.006,7,0)
save('housing')
band(0,.387,.46,-.05,-.025)
for i in range(36):
    a=i*tau/36
    sector(2,a,a+.161,.39,.455,-.053,-.05)
    # Constellation tracery, individual stars and index ticks.
    for j in range(5):
        x=(j-2)*.021
        y=.422+.015*sin((i+3)*(j+1)*1.71)
        if j:
            prism(7,a+.08,[(x-.021,last-.0015),(x,y-.0015),(x,y+.0015),(x-.021,last+.0015)],-.057,-.054)
        prism(11,a+.08,[(x,y-.006),(x+.005,y),(x,y+.006),(x-.005,y)],-.059,-.057)
        last=y
    sector(4,a+.073,a+.087,.441,.453,-.057,-.054)
save('rotor')
# Two crystal wings flanking a faceted luminous keystone.
for side in (-1,1):
    wing=[(.004,.419),(.074,.491),(.069,.516),(.004,.45)]
    if side<0: wing=[(-x,y) for x,y in reversed(wing)]
    prism(7,0,wing,-.096,-.089)
    for j in range(3):
        k=side*(.075+.024*j)
        sector(11,k-.007,k+.007,.515,.531,-.097,-.09)
prism(11,0,[(0,.455),(.029,.493),(0,.528),(-.029,.493)],-.098,-.091)
prism(7,0,[(0,.471),(.014,.493),(0,.512),(-.014,.493)],-.1,-.098)
save('lock')
for name in ['surface','surge']:
    def point(j,i):
        r=i/14
        a=j*tau/72
        wave=sin(a*5+r*13)+.6*cos(a*9-r*18)
        depth=.035+.023*r*(1-r)*wave if name=='surface' else .04+.92*(1-r*r)**2*(1+.14*wave*r)
        return (.373*r*sin(a),.373*r*cos(a),-depth)
    for i in range(14):
        for j in range(72):
            A,B,C,D=point(j,i),point(j,i+1),point(j+1,i+1),point(j+1,i)
            for q in [(A,B,C),(A,C,D)]:
                tri(0,*q,uv=[(.5+x/.76,.5+y/.76) for x,y,z in q])
    save(name)
