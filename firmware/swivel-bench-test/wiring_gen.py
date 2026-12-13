W,H=1720,1160
o=[]
def t(x,y,s,size=13,w=400,fill="#222",anchor="start",font="Inter"):
    o.append(f'<text x="{x}" y="{y}" font-family="{font}" font-size="{size}" font-weight="{w}" fill="{fill}" text-anchor="{anchor}">{s}</text>')
def r(x,y,w,h,fill,rx=8,stroke="none",sw=0):
    o.append(f'<rect x="{x}" y="{y}" width="{w}" height="{h}" rx="{rx}" fill="{fill}" stroke="{stroke}" stroke-width="{sw}"/>')
def wire(pts,color,label=None,lw=5,seg=0,frac=0.5,edge=None,tc=None):
    d="M"+" L".join(f"{x},{y}" for x,y in pts)
    o.append(f'<path d="{d}" stroke="#fafaf7" stroke-width="{lw+6}" fill="none" stroke-linejoin="round" stroke-linecap="round"/>')
    if edge: o.append(f'<path d="{d}" stroke="{edge}" stroke-width="{lw+3}" fill="none" stroke-linejoin="round" stroke-linecap="round"/>')
    o.append(f'<path d="{d}" stroke="{color}" stroke-width="{lw}" fill="none" stroke-linejoin="round" stroke-linecap="round"/>')
    if label:
        (x1,y1),(x2,y2)=pts[seg],pts[seg+1]
        cx,cy=x1+(x2-x1)*frac,y1+(y2-y1)*frac
        wd=len(label)*7.4+14
        r(cx-wd/2,cy-10,wd,20,"#fff",rx=4,stroke=tc or color,sw=1.5)
        t(cx,cy+4.5,label,11,700,tc or color,"middle","JetBrains Mono")
def pad(x,y,sq=False):
    if sq: o.append(f'<rect x="{x-9}" y="{y-9}" width="18" height="18" rx="2" fill="#c9c9c9"/><circle cx="{x}" cy="{y}" r="4" fill="#333"/>')
    else: o.append(f'<circle cx="{x}" cy="{y}" r="9" fill="#c9c9c9"/><circle cx="{x}" cy="{y}" r="4" fill="#333"/>')
def xpad(x,y): o.append(f'<circle cx="{x}" cy="{y}" r="9" fill="#c9a227"/><circle cx="{x}" cy="{y}" r="4" fill="#333"/>')
def ground(x,y,label=True):
    for i,wd in enumerate((26,16,6)):
        o.append(f'<line x1="{x-wd/2}" y1="{y+i*6}" x2="{x+wd/2}" y2="{y+i*6}" stroke="#1d1d1f" stroke-width="3"/>')

RED="#d63a2f"; G="#1d1d1f"; V33="#d9a400"; EN="#2f6fd6"; PH="#1f9d55"; SLP="#8a4fd0"; CS="#e07b16"; EA="#0f9aa8"; EB="#d0408a"
r(0,0,W,H,"#fafaf7",rx=0)
t(40,52,"Swivel motor: bench test wiring",30,700)
t(40,80,"XIAO ESP32-C6 + Pololu DRV8874 + goBILDA Yellow Jacket with encoder. Boards drawn as they look from the labelled side (DRV8874 from your photo). Pins follow firmware-plan.md §6.",14,400,"#555")

# ---- DRV8874, as photographed ----
DL,DR,DT=640,860,260
row=lambda k: DT+50+k*70
DB=row(6)+45
r(DL,DT,DR-DL,DB-DT,"#1f5b4a",rx=6)
t((DL+DR)/2,DT-34,"Pololu DRV8874 carrier",17,700,"#1f5b4a","middle")
t((DL+DR)/2,DT-16,"labelled side up, VIN top-left",11,400,"#555","middle")
r((DL+DR)/2-28,DT+40,56,70,"#e8e8e8",rx=3); t((DL+DR)/2,DT+82,"Pololu",9,700,"#1f5b4a","middle")
Lnames=["VIN","GND","OUT1","OUT2","IMODE","FLT","CS"]; Rnames=["VM","GND","IN1/EN","IN2/PH","PMODE","SLP","VREF"]
DLp={};DRp={}
for k,n in enumerate(Lnames):
    y=row(k); pad(DL+22,y,n=="GND"); DLp[n]=(DL+22,y); t(DL+40,y+4,n,12,700,"#fff","start","JetBrains Mono")
for k,n in enumerate(Rnames):
    y=row(k); pad(DR-22,y,n=="GND"); DRp[n]=(DR-22,y); t(DR-40,y+4,n,12,700,"#fff","end","JetBrains Mono")
for n in ("IMODE","FLT"): x,y=DLp[n]; t(DL-8,y+4,"no wire",11,400,"#999","end")
for n in ("VM","GND","VREF"): x,y=DRp[n]; t(DR+8,y+4,"no wire",11,400,"#999","start")

# ---- XIAO, labelled side up, USB-C at the top ----
XL,XR,XT=1100,1320,200
xrow=lambda i: XT+40+i*70
XB=xrow(6)+40
r(XL,XT,XR-XL,XB-XT,"#1d1d1f",rx=22)
r((XL+XR)/2-45,XT-26,90,46,"#bdbdbd",rx=8,stroke="#888",sw=1.5)
t((XL+XR)/2,XT+78,"USB-C to the Mac",10,600,"#bbb","middle"); t((XL+XR)/2,XT+92,"(power, flash, console)",9,400,"#999","middle")
t((XL+XR)/2,XB+30,"Seeed XIAO ESP32-C6",17,700,"#222","middle")
t((XL+XR)/2,XB+48,"top side up, USB-C at the top",11,400,"#555","middle")
r(XL+70,XT+120,XR-XL-140,230,"#d9d9d9",rx=6)
XLp={};XRp={}
for i,n in enumerate(["D0","D1","D2","D3","D4","D5","D6"]):
    y=xrow(i); xpad(XL+22,y); XLp[n]=(XL+22,y); t(XL+40,y+4,n,12,600,"#ddd","start","JetBrains Mono")
for i,n in enumerate(["5V","GND","3V3","D10","D9","D8","D7"]):
    y=xrow(i); xpad(XR-22,y); XRp[n]=(XR-22,y)
    if n=="3V3": r(XR-80,y-11,40,22,"#fff",rx=4,stroke="#666",sw=1); t(XR-60,y+4,n,11,700,"#222","middle","JetBrains Mono")
    elif n=="GND": r(XR-80,y-11,40,22,"#fff",rx=4,stroke="#666",sw=1); t(XR-60,y+4,n,11,700,"#222","middle","JetBrains Mono")
    else: t(XR-40,y+4,n,12,600,"#ddd","end","JetBrains Mono")
t(XL+40,xrow(6)+20,"(unused)",10,400,"#888","start")
t(XR-40,xrow(0)+20,"(empty)",10,400,"#888","end")
for n in ("D10","D9","D8","D7"): x,y=XRp[n]; t(XR-40,y+20,"(lift)",10,400,"#888","end")

# ---- supply ----
SX,SY=60,140
r(SX,SY,200,96,"#2b2b2b",rx=12)
t(SX+100,SY+40,"12 V 5 A supply",16,700,"#fff","middle"); t(SX+100,SY+62,"wall brick or bench supply",12,400,"#bbb","middle"); t(SX+100,SY+80,"start with it OFF",12,700,"#f3b0aa","middle")
t(SX+208,SY+44,"+",15,700,RED); t(SX+208,SY+96,"−",17,700,G)
wire([(SX+200,SY+50),(400,SY+50),(400,row(0)),DLp["VIN"]],RED,"+12 V  18-20 AWG",seg=2,frac=0.45)
wire([(SX+200,SY+90),(370,SY+90),(370,row(1)),DLp["GND"]],G,"GND  18-20 AWG",seg=2,frac=0.45)
# cap
r(585,row(0)+12,20,46,"#2d4fa0",rx=4)
o.append(f'<line x1="595" y1="{row(0)}" x2="595" y2="{row(0)+12}" stroke="#777" stroke-width="2"/><line x1="595" y1="{row(0)+58}" x2="595" y2="{row(1)}" stroke="#777" stroke-width="2"/>')
t(430,row(0)-14,"optional 100 µF ≥25 V cap",10,400,"#555","start"); t(578,row(0)+40,"stripe (−) to GND",10,400,"#555","end")

# ---- motor (left middle), leads from its rear ----
MY=row(2)-40
r(40,MY+20,70,80,"#9a9a9a",rx=6); t(75,MY+64,"gearbox",10,600,"#222","middle")
r(110,MY,120,120,"#f2c200",rx=10); r(230,MY+10,170,100,"#2a2a2a",rx=14); t(315,MY+64,"motor",12,700,"#ddd","middle")
t(40,MY-12,"goBILDA Yellow Jacket 5203 (50.9:1, 12 V) on the 28:1 worm gearbox",12,700,"#222","start")
wire([(400,row(2)),DLp["OUT1"]],RED,"red → OUT1",frac=0.5)
wire([(400,row(3)),DLp["OUT2"]],G,"black → OUT2",frac=0.5)
# encoder plug under the motor rear
PX,PY=300,MY+112
r(PX-62,PY,124,30,"#eee",rx=3,stroke="#999",sw=1); t(PX,PY+12,"encoder JST XH",9,600,"#444","middle"); [t(PX+dx,PY+25,n,9,700,"#444","middle","JetBrains Mono") for dx,n in ((-45,"4"),(-15,"3"),(15,"2"),(45,"1"))]
eB,eA,eG,eV=(PX-45,PY+30),(PX-15,PY+30),(PX+15,PY+30),(PX+45,PY+30)
B0,B1,B2,B3=830,860,890,920
wire([eG,(eG[0],PY+56)],RED); ground(eG[0],PY+56); t(eG[0],PY+84,"GND",10,700,G,"middle","JetBrains Mono")
for i,s2 in enumerate(["Plug: 1 VCC black, 2 GND red,","3 A yellow, 4 B white.","Colours are backwards from usual:","black is power, red is ground.","Black goes to 3V3, never 12 V."]): t(PX+60,PY+60+i*16,s2,11,700 if i>=2 else 400,"#b3261e" if i>=2 else "#333","start")
# right-side lanes
RA,RB,RC=XR+60,XR+90,XR+120
T1,T2,T3=XT-60,XT-85,XT-110
wire([eV,(eV[0],B0),(XR+42,B0),(XR+42,xrow(2)),XRp["3V3"]],G,"black (VCC) → 3V3",seg=1,frac=0.5)
wire([DLp["CS"],(600,row(6)),(600,B1),(RA,B1),(RA,T1),(XL+22,T1),XLp["D0"]],CS,"CS → D0",seg=2,frac=0.55)
wire([eA,(eA[0],B2),(RB,B2),(RB,T2),(1050,T2),(1050,xrow(1)),XLp["D1"]],"#f2c200",edge="#b08d00",tc="#8a6d00",label="yellow (A) → D1",seg=1,frac=0.72)
wire([eB,(eB[0],B3),(RC,B3),(RC,T3),(1030,T3),(1030,xrow(2)),XLp["D2"]],"#ffffff",edge="#8a8a8a",tc="#555",label="white (B) → D2",seg=1,frac=0.86)
# logic
wire([XLp["D3"],DRp["IN1/EN"]],EN,"D3 → EN (PWM)",frac=0.45)
wire([XLp["D4"],DRp["IN2/PH"]],PH,"D4 → PH",frac=0.45)
wire([XLp["D5"],(980,xrow(5)),(980,row(5)),DRp["SLP"]],SLP,"D5 → SLP",seg=2,frac=0.5)
p=DRp["PMODE"]; wire([p,(895,p[1]),(895,p[1]+22)],G); ground(895,p[1]+22); t(908,p[1]+46,"to GND",11,700,G,"start","JetBrains Mono")
g=XRp["GND"]; wire([g,(XR+12,g[1]),(XR+12,g[1]+16)],G,lw=4); ground(XR+12,g[1]+16)

# ground box
BX,BY=1462,250
r(BX,BY,240,196,"#fff1ef",rx=8,stroke="#d63a2f",sw=1.5)
t(BX+14,BY+26,"Every ground symbol",14,700,"#b3261e"); t(BX+14,BY+44,"is the same wire",14,700,"#b3261e")
for i,s2 in enumerate(["Join XIAO GND, encoder GND","and PMODE to the DRV8874's","GND pin (either one; they're","joined on the board).","A breadboard − rail works.","Without this shared ground","nothing will work."]): t(BX+14,BY+70+i*17,s2,12,400,"#333")

NY=985
t(40,NY,"Check before power",15,700)
for i,s in enumerate(["1. PMODE must go to GND. It floats by default, which puts the driver in the wrong mode.",
"2. Encoder plug: pin 1 black = VCC (to 3V3), pin 2 red = GND, pin 3 yellow = A (D1), pin 4 white = B (D2). Black is power here.",
"3. Encoder VCC goes to 3V3: never 12 V (it is a 3.3-5 V encoder), and not 5 V, so A and B stay at 3.3 V logic.",
"4. 12 V goes to VIN, not VM. The XIAO runs from USB on the bench: nothing on its 5V pin."]):
    t(40,NY+24+i*20,s,13,400,"#333")
t(1060,NY,"Order",15,700)
for i,s in enumerate(["Flash with 12 V off  →  12 V on  →  press RESET on the XIAO","Stop any time: Enter on an empty line, `stop`, or BOOT","Wrong direction? Fine: `set flip 1`, or swap OUT1/OUT2"]):
    t(1060,NY+24+i*20,s,13,400,"#333")
open("/home/claude/diagram/swivel-bench-wiring.svg","w").write(f'<svg xmlns="http://www.w3.org/2000/svg" width="{W}" height="{H}" viewBox="0 0 {W} {H}">'+"\n".join(o)+"</svg>")
