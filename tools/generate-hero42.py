#!/usr/bin/env python3
"""Expand the authored OT6.5 CustomCharacterPart catalog from a PAK listing.
Run against the OT6.5 catalog and PAK listing; output is included in the overlay.
Raw skeletal meshes are audited, not misrepresented as CustomCharacterParts.
"""
import collections, json, pathlib, re, sys
root=pathlib.Path(__file__).resolve().parents[1]
util=root/'Limbo-Backend/src/util'; hdr=root/'src/gameserver/hero_variants.h'
paths=[l.split('\t')[0] for l in pathlib.Path(sys.argv[1]).read_text(encoding='utf-8-sig').splitlines()]
prefix='FortniteGame/Content/Characters/CharacterParts/'
parts=[p[len(prefix):-7] for p in paths if p.startswith(prefix) and p.endswith('.uasset')]
assert len(parts)==160, len(parts)
def obj(p): return '/Game/Characters/CharacterParts/'+p+'.'+p.rsplit('/',1)[1]
def name(p): return p.rsplit('/',1)[1]
old=json.loads((util/'heroVariants.json').read_text()); pairs=json.loads((util/'heroPairCatalog.json').read_text())
rx=re.compile(r'\{"([^"]+)","([^"]+)",(\d),L"([^"]+)",L"([^"]+)"(?:,(true|false),(true|false))?(?:,L"([^"]+)",(\d))?\}')
entries={}
for m in rx.finditer(hdr.read_text()):
 i,c,g,b,h,a,p,accessory,slot=m.groups();
 if not accessory: entries[i]=(c,int(g),b,h,a!='false',p=='true',None,0)
assert set(entries).issubset(pairs)
pairs={i:pairs[i] for i in entries}
# Preserve old saved IDs and aliases exactly. Actual unused placeholder heads get real paths.
body_classes={
 'M_S_Clubkid':'outlander','M_S_Construction':'constructor','M_S_Karate':'ninja','M_S_Ninja':'ninja',
 'M_L_Body_01':'constructor','M_L_Constructor_01':'constructor','M_L_Technician_01':'constructor','MPR_SK_L_MALE_Base':'constructor','MPR_SK_L_MALE_Base_Modified':'constructor',
 'M_M_Body_01':'commando','M_Med_Soldier_01':'commando','MPR_M_Med_Soldier_Naked':'commando','MPR_M_Med_Soldier_Skinned':'commando',
 'M_Sml_Ninja_03':'ninja','M_Sml_Ninja_04':'ninja','MPR_SK_S_MALE_Base':'ninja',
 'F_LRG_Constructor':'constructor','F_Med_Soldier_01':'commando','F_S_Construction':'constructor','F_S_Construction3':'constructor','F_S_PartyGown':'outlander','F_S_Phantom':'ninja','F_SML_Outlander':'outlander','F_SML_Scavenger':'outlander'}
assert set(body_classes)=={name(p) for p in parts if '/Bodies/' in p}
base_by_body=collections.defaultdict(list)
for b in parts:
 if '/Bodies/' not in b: continue
 c=body_classes[name(b)]; g=1 if b.startswith('Male/') else 2
 family=b.split('/Bodies/')[0]; heads=[h for h in parts if h.startswith(family+'/Heads/')]
 for h in heads:
  key=(c,g,obj(b),obj(h))
  existing=next((i for i,e in entries.items() if e[:4]==key and e[4] and not e[6]),None)
  if existing: base_by_body[b].append(existing); continue
  i=f'{c}_{g}_{name(b)}_{name(h)}'
  if i in entries: i+='__actual42'
  assert i not in entries
  entries[i]=(c,g,obj(b),obj(h),True,True,None,0)
  base_by_body[b].append(i)
# Keep old explicit aliases excluded rather than pretending they are distinct meshes.
# Give each accessory a candidate on every body. Select different authored head on each
# successive accessory, so the catalog is bounded rather than a full cartesian product.
slots={'Hats':2,'Backpacks':3,'Charms':4,'FaceAccessories':5}
empty={'Hat_None','NoBackpack','NoCharm','NoFaceAccessory'}
accessories=[p for p in parts if p.split('/')[0] in slots and name(p) not in empty]
for b,ids in base_by_body.items():
 for j,a in enumerate(accessories):
  base=ids[j%len(ids)]; c,g,bp,hp,_,prototype,_,_=entries[base]
  i=f'{base}__a{j:03d}'
  assert i not in entries
  entries[i]=(c,g,bp,hp,True,prototype,obj(a),slots[a.split('/')[0]])
# Skin/hair swatches are appearance candidates, unlike gameplay team colors.
swatch_prefix='FortniteGame/Content/Characters/CharacterColorSwatches/'
swatches=[p[len(swatch_prefix):-7] for p in paths if p.startswith(swatch_prefix) and p.endswith('.uasset') and p[len(swatch_prefix):].startswith(('Hair/','Skin/'))]
for b,ids in base_by_body.items():
 for j,swatch in enumerate(swatches):
  base=ids[j%len(ids)]; c,g,bp,hp,_,prototype,_,_=entries[base]
  if swatch.startswith('Skin/') and not name(swatch).startswith('M_' if g==1 else 'F_'): continue
  i=f'{base}__a{112+j:03d}'
  assert i not in entries
  entries[i]=(c,g,bp,hp,True,prototype,'/Game/Characters/CharacterColorSwatches/'+swatch+'.'+name(swatch),7 if swatch.startswith('Hair/') else 6)
new={c:{str(g):[] for g in (1,2)} for c in old}
rows=[]; accessories_by_id={}
for i,(c,g,b,h,enabled,prototype,a,slot) in entries.items():
 new[c][str(g)].append(i); pairs[i]=[name(b.split('.')[0]),name(h.split('.')[0])]
 row=f'    {{"{i}","{c}",{g},L"{b}",L"{h}",{str(enabled).lower()},{str(prototype).lower()}'
 if a:
  row+=f',L"{a}",{slot}'; accessories_by_id[i]=name(a.split('.')[0])
 rows.append(row+'},')
header='''#pragma once
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>
namespace otvariants {
struct Variant {const char* id;const char* hero;int gender;const wchar_t* body;const wchar_t* head;bool recruitable=true;bool prototype=false;const wchar_t* accessory=nullptr;int accessorySlot=0;};
inline constexpr Variant Catalog[]={
'''+ '\n'.join(rows)+'''\n};
inline const Variant* Find(const std::string& id){
    static const auto index=[](){std::unordered_map<std::string_view,const Variant*> result;
        result.reserve(sizeof(Catalog)/sizeof(Catalog[0]));for(const auto& v:Catalog)result.emplace(v.id,&v);return result;}();
    const auto it=index.find(std::string_view(id));return it==index.end()?nullptr:it->second;
}
inline const std::vector<const Variant*>& BaseCatalog(){
    static const auto base=[](){std::vector<const Variant*> result;for(const auto& v:Catalog)if(!v.accessory)result.push_back(&v);return result;}();
    return base;
}
}
'''
hdr.write_text(header)
for f,d in [('heroVariants.json',new),('heroPairCatalog.json',pairs),('heroAccessories42.json',accessories_by_id)]: (util/f).write_text(json.dumps(d,indent=2)+'\n')
# Full exact PAK path inventory for human inspection, including raw model/texture candidates.
report={'authoredParts':[prefix+p+'.uasset' for p in parts], 'rawModelCandidates':[p for p in paths if '/Characters/Player/' in p and re.search(r'/(?:Mesh|Meshes|ProofOfConcept)/[^/]+\.uasset$',p,re.I) and not re.search(r'Skeleton|Physics|Anim|_PHAT',p,re.I)], 'colorSwatches':[p for p in paths if '/CharacterColorSwatches/' in p], 'counts':{}}
for c,gs in new.items():
 for g,ids in gs.items():
  enabled=[i for i in ids if entries[i][4]]
  report['counts'][f'{c}_{g}']={'bodies':len(set(entries[i][2] for i in enabled)), 'basePairs':sum(not entries[i][6] for i in enabled), 'accessoryCandidates':sum(2<=entries[i][7]<=5 for i in enabled), 'colorCandidates':sum(entries[i][7]>=6 for i in enabled)}
(root/'tools/hero42-asset-audit.json').write_text(json.dumps(report,indent=2)+'\n')
print(json.dumps(report['counts'],indent=2)); print('accessories',len(accessories),'skin/hair swatches',len(swatches),'body parts',len(base_by_body),'entries',len(entries))
