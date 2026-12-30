# late.py <ag_wide_late.h> <logs of mklateart.sh's engine...>: the pieces of the stages whose art was not there yet (or no more) while they stood at a side:
# art there that the same piece never has in the middle. For each of them the art it has in the middle (one with several there is water or the like: left out).
import sys,collections
mid=collections.defaultdict(collections.Counter); side=collections.defaultdict(collections.Counter); where=collections.defaultdict(set)
for n in sys.argv[2:]:
    for l in open(n):
        c,k,r,s,m,f=l.split(); ck=(int(c,16),int(k,16)); s=int(s,16)
        (mid if r=='M' else side)[ck][s]+=int(m)
        where[ck].add(n)
late=sorted(ck for ck in side if ck in mid and len(mid[ck])==1 and any(s not in mid[ck] for s in side[ck]))
rows=[(c,k,s) for c,k in late for s in sorted(mid[(c,k)])]
with open(sys.argv[1],'w',newline='\n') as f:
    f.write('/* made by make_late.py: pieces of the stages whose art is loaded later than they come into the wider view, or is gone before they leave it:\n   where on the map, which art, and the sum of the right art */\n')
    for i in range(0,len(rows),4): f.write('  '+' '.join('{ 0x%06x, 0x%05x, 0x%08x },'%r for r in rows[i:i+4])+'\n')
    if not rows: f.write('  { 0, 0, 0 },\n')
print('pieces',len(set(mid)|set(side)),'in the middle',len(mid),'late',len(late),'lines',len(rows),'with several arts in the middle',sum(len(v)>1 for v in mid.values()),'of the late ones',sum(len(mid[ck])>1 for ck in late),'only at a side',sum(ck not in mid for ck in side))
