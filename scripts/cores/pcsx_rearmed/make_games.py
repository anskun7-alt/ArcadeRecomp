# ps1patch.py <ram>: writes the part "shots, newcomers, on the screen or not" of ag_wide_games.h for Metal Slug X (USA)
import struct,sys
d=open(sys.argv[1],'rb').read(); w=lambda a: struct.unpack_from('<I',d,a)[0]
R=dict(zero=0,at=1,v0=2,v1=3,a0=4,t0=8,s1=17,ra=31)
I=lambda op,s,t,i: op<<26|R[s]<<21|R[t]<<16|(i&0xffff)
J=lambda a,op=2: op<<26|((0x80000000|a)&0xfffffff)>>2
M=56; L=[]; taken=[]
def p(a,new,s=''): L.append((a,w(a),new,s))
def num(a,old,new,s=''):
    assert w(a)&0xffff==old&0xffff and w(a)>>26 in(9,10,11),hex(a); p(a,w(a)&0xffff0000|new&0xffff,s)
def cave(a,code,s):
    taken.append((a,a+4*len(code)+(4 if code[-1]>>26==2 else 0))); assert all(x[1]<=y[0] for x,y in zip(sorted(taken),sorted(taken)[1:])),hex(a)   # (what stands behind a jump is still carried out)
    for k,c in enumerate(code): assert w(a+4*k)==0,hex(a+4*k); p(a+4*k,c,s if k==0 else '') if c else None
# on the screen: 0..320 becomes -56..376. The place is a number without a sign, so a few more lines are needed
V=lambda n: n-0x10000   # (the notes at F2xx, counted from 80010000)
SUM=lambda a,b,c: R[a]<<21|R[b]<<16|R[c]<<11|0x21
cave(0xf220,[2<<16|2<<11|16<<6|3, I(15,'zero','at',0x8001), I(33,'at','at',V(0xf214)), 0, SUM('v0','at','v0'), 31<<21|8, I(11,'v0','v0',321+2*M)],'on the screen or not: from -(what F214 says) on, 433 wide')
first=True
for a in (0x32CEC,0x3A8E0,0x3B410,0x3D270,0x3E1E4,0x3E510,0x3E844,0x3EA6C,0x55538,0xB2250):
    assert w(a)==0x2c420141 and w(a-4)==0 and w(a-8)>>26==37 and w(a-8)&0xffff==142,hex(a)
    p(a-4,J(0xf220,3),'shots and what flies: asked there' if first else ''); p(a,2<<16|2<<11|16<<6); first=False
num(0x2BE34,48,48+M,'the same with a margin of its own'); num(0x2BE3C,416,416+2*M); num(0x39D90,16,16+M); num(0x39D98,353,353+2*M)
num(0x3D030,385,385+M); num(0x3DC50,320,320+M); num(0xA5704,32,32+M); num(0xA5708,384,384+2*M)
num(0xACFE8,-31,-31-M); num(0xAD00C,352,352+M); num(0xB2620,321,321+M); num(0xAF1C8,-64,-64-M); num(0xAF1D4,449,449+M)
# (pushed along by what moves, 28 to 292: main_lines() in ag_wide.c)
# (an enemy may shoot from 17 to 303: main_lines() in ag_wide.c)
# "gone out of the picture, so take it away": one rule for 45 kinds of things, its edges are numbers in memory (left, top, right, bottom)
assert w(0x84F0C)==0 and w(0x84F10)==256<<16|320
p(0x84F0C,-M&0xffff,'who leaves the picture is taken away: at the new edges'); p(0x84F10,256<<16|320+M)
# the list of the stage
p(0x5BE3C,w(0x5BE40),"the stage's list: each line 56 dots earlier"); p(0x5BE40,w(0x5BE3C)); p(0x5BE44,J(0xf430)); p(0x5BE48,0); p(0x5BE54,J(0xf1c0,3),'how much earlier: noted at F210')
cave(0xf1c0,[I(15,'zero','v0',0x800f), I(33,'v0','v0',-9430), R['ra']<<21|R['s1']<<11|0x21, R['v1']<<21|R['v0']<<16|R['v1']<<11|0x23, I(9,'v1','v1',M),
  I(1,'v1','at',2), I(15,'zero','at',0x8001), R['v1']<<11|0x21, J(0x5BDC8,3), I(41,'at','v1',-0xdf0), I(15,'zero','at',0x8001), R['s1']<<21|8, I(41,'at','zero',-0xdf0)],'(goes on with the line, then the note is wiped)')
SLT=R['v0']<<21|R['v1']<<16|R['v0']<<11|0x2a
cave(0xf430,[I(33,'s1','at',2), 0, I(4,'at','v1',3), 0, J(0xf528), 0, J(0x5BE4C), SLT],'but "until the camera is there", where it halts, stays as it is: art is exchanged then')
cave(0xf528,[I(10,'v1','at',17), I(5,'at','zero',10), I(37,'s1','at',4), 0, I(14,'at','at',0x608), I(5,'at','zero',5), I(37,'s1','at',8), 0, I(14,'at','at',8), I(4,'at','zero',2), 0, I(9,'v1','v1',-M), J(0x5BE4C), SLT],
  'and so do "until the camera has begun to move" (place 1: the last boss, where the player walks in first), and a line that starts loading art from the disc: it is written over the scene before')
# scenery that moves (its art is written again and again): put up at one place of the walk and taken away at another. That stays as it is:
# later its art would be written over what the game has put there for the next part of the stage
p(0x272E0,w(0x272E4),'moving scenery: put up 56 dots earlier; another kind (2B830) taken away 56 later'); p(0x272E4,w(0x272E0)); p(0x272E8,I(9,'v1','v1',-M)); assert w(0x2B830)==0
p(0x2B830,I(9,'v1','v1',-M))
# a part of the stage whose memory already holds something else (it is out of the old picture): left out, where a row of parts begins and further on
R.update(s2=18,s3=19,fp=30,t2=10); SUB=lambda a,b,c: SUM(a,b,c)|2
assert w(0x18878)==SUB('fp','t0','fp') and w(0x18880)==0 and w(0x19148)==0
p(0x18878,J(0xf2d0),'a part of the stage that is gone already: left out')
cave(0xf2d0,[I(37,'s3','at',0), SUB('fp','t0','fp'), I(14,'at','at',0x23), I(4,'at','zero',8), 0, I(9,'s2','s2',16), I(35,'s2','s3',0), SUM('t2','fp','t2'),
  1<<26|19<<21|1<<16|5, SUM('zero','zero','t0'), J(0xf490), I(37,'s2','fp',8), J(0x18880), I(37,'s2','v0',12), J(0x191c8)],'')
cave(0xf490,[I(13,'zero','at',0xffff), I(4,'fp','at',3), 0, J(0xf2d0), 0, I(36,'s3','at',4), 0, R['at']<<16|R['at']<<11|4<<6, SUB('at','t2','at'), 1<<26|R['at']<<21|3, 0,
  SUM('at','zero','t0'), SUM('zero','zero','t2'), J(0x18870), 0],'the next one goes on for ever (the ground under the train): then it also fills the place of the part that is gone')
_h=w(0x19144); p(0x19144,J(0xf310)); p(0x19148,_h); cave(0xf310,[I(37,'s3','at',0), 0, I(14,'at','at',0x23), I(5,'at','zero',3), 0, J(0x1914c), 0, J(0x191c8)],'')
# parts on top of each other (the tower): a layer that begins at 0 now has a place below 0 to start from, which this branch forgot
R['s6']=22; assert w(0x18af4)==SUM('s6','zero','t2')
p(0x18af4,SUB('s6','t2','t2'),'the top of the tower in mission 2: where the layer starts can be left of its beginning')
# art that is changed all the time (12 pictures in turn): its thing lives on beside the old picture, but the next art may be there already
assert w(0x1C470)==J(0x778E4,3) and w(0x1C46C)==I(9,'a0','a0',4)
p(0x1C470,J(0xf338,3),'moving art: only if the picture is still there (it begins with 0x10)')
cave(0xf338,[I(35,'a0','at',-4), 0, I(14,'at','at',0x10), I(4,'at','zero',3), 0, J(0x1C4A4), 0, J(0x778E4)],'')
p(0x5C3B4,J(0xf3d0),'and what it makes, if its place is counted from the picture: that much further right; from 320 on 56 further out, from below 0 56 the other way')
R['a2']=6; ADD=R['a2']<<21|R['at']<<16|R['a2']<<11|0x21; BACK=J(0x5C3BC); H=lambda n: 15<<26|R['at']<<16|n&0xffff
cave(0xf360,[w(0x5C3B4), I(12,'t0','at',0x80), I(4,'at','zero',14), I(35,'v1','at',136), 0, I(5,'at','zero',11), I(33,'s1','at',4), 0,   # a place in the stage, or on another thing: as it is
  1<<26|R['at']<<21|10, I(10,'at','at',320), I(4,'at','zero',10), H(0x8001), I(37,'at','at',-0xdf0), 0,
  R['at']<<16|R['at']<<11|16<<6, BACK, ADD,      # inside
  BACK, 0, J(0xf260), H(0x8001), J(0xf240), H(0x8001)],'')      # as it is; from the left; from the right
R['s3']=19
cave(0xf3d0,[I(12,'t0','v0',0x80), I(4,'v0','zero',17), I(35,'v1','v0',136), 0, I(5,'v0','zero',14), I(37,'s3','v0',-6), 0, I(9,'v0','v0',-0x200), I(5,'v0','zero',10), I(33,'s3','v0',-4),   # right behind a line "until walked X"
  15<<26|R['at']<<16|0x800f, I(33,'at','at',-0x24d6), I(9,'v0','v0',-56), R['v0']<<21|R['at']<<16|R['v0']<<11|0x23, I(9,'v0','at',8), I(11,'at','at',9), I(4,'at','zero',2), R['v0']<<16|R['v0']<<11|16<<6,
  R['a2']<<21|R['v0']<<16|R['a2']<<11|0x21, J(0xf360)],'the camera seldom stands exactly at a place 56 earlier: what it is too far (up to 8) is taken off')
for a,v in ((0xf240,0xf218),(0xf260,0xf21c)):
    cave(a,[I(33,'at','at',V(v)), I(37,'s1','v0',2), R['at']<<16|R['at']<<11|16<<6, J(0xf450), I(9,'v0','v0',-0xa8)],'as far as the note there says')
cave(0xf450,[I(4,'v0','zero',7), I(9,'v0','v0',-3), I(4,'v0','zero',5), I(9,'v0','v0',-3), I(4,'v0','zero',3), 0, BACK, ADD, 1<<26|R['at']<<21|1<<16|2, R['at']<<16|R['at']<<11|1<<6|3, R['at']<<16|R['at']<<11|2<<6|3, BACK, ADD],
  'but the lorries on the train (kinds A8, AB, AE) half of it from the right, an eighth from the left: further out there is no wagon under them, and they never came')
# a thing that keeps to flat ground stands still on a slope. The car on the wall of mission 4 now begins on one, right of the old picture: it may roll down
R['a1']=5; assert w(0x22080)==I(9,'zero','v1',0x4000) and w(0x22084)==I(4,'v0','v1',11) and w(0x22088)==0
p(0x22084,J(0xf500),'the car on the wall of mission 4 begins on a slope now: it may roll down (else the mission does not go on)')
cave(0xf500,[I(4,'v0','v1',7), I(35,'a1','v0',0), I(15,'zero','v1',0x8012), I(13,'v1','v1',0xebc8), I(4,'v0','v1',3), 0, J(0x2208C), 0, J(0x220B4)],'')
# a stage of more pieces than there is room for: what is left over is not laid
R['sp']=29; R['s2']=18; R['s4']=20; R['s0']=16
assert w(0x18e10)==I(37,'s4','v1',0)
p(0x18e10,J(0xf280),'no room left for a piece, or for a change of the page of art: leave it out')
cave(0xf280,[I(35,'sp','at',108), I(35,'sp','v1',116), I(12,'at','at',0xffff), I(13,'zero','v0',0xb900), I(4,'at','v0',12), I(13,'zero','v0',0xdf00), I(4,'at','v0',10), I(12,'v1','v1',0xffff),
  I(13,'zero','v0',0x2360), I(4,'v1','v0',7), I(13,'zero','v0',0x2b60), I(4,'v1','v0',5), 0, I(37,'s4','v1',0), J(0x18e18), 0, 0, J(0x18f94), 0],'')
print('/* what moves (made by make_games.py) */')
for a,b,c,s in L: print('  { 0x%06x, 0x%08x, 0x%08x },%s'%(a,b,c,'   /* %s */'%s if s else ''))
