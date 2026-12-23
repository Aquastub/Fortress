// Read-only enumeration of original local PAK indexes, including categories omitted by earlier filtered indexes.
// node tools/legacy-feature-audit.js <original Content directory or pak> [output JSON]
const fs = require('fs');
const path = require('path');
const {spawnSync} = require('child_process');
const categories = {
  hud: /\/ui\/.*(?:clock|timeofday|daynight|day_night|nightfall|compass|hud|survival|storm|status|minimap|mapwidget)/i,
  limbo: /(?:^|\/)[^/]*(?:limbo|fortnight|projectfortress|project_fortress|protohub|prototypehub)[^/]*(?:\/|$)/i,
  missions: /\/missions\/.*(?:secondary|encampment|survivor|anomal|pylon|fragment|siphon|radar|rescue|campclear|deliver|escort|weather|stormshield)/i,
  ai: /\/(?:ai|aidirector|characters\/enemies)\/.*(?:patrol|encounter|goal|sleep|wake|spawn|wander|horde|aggro|behavior|behaviour|bt_|proto|legacy)/i,
  heroParts: /\/characters\/.*(?:\/characterparts\/|proto|\/heads\/|\/bodies\/|soldier|constructor|outlander|ninja)/i,
  animation: /\/(?:characters|animations)\/.*(?:death|dying|idle|prototype|proto|legacy|selection|ragdoll)/i,
  audio: /\/(?:sounds|audio|music)\/.*(?:announc|ray|music|night|dayphase|day_night|legacy|proto)/i,
  earlyWorld: /\/(?:maps|environment|world)\/.*(?:proto|legacy|fortress|limbo|fortnight|tutorial|onboarding|old)/i
};
function walk(dir, out) {
  for (const e of fs.readdirSync(dir,{withFileTypes:true})) {
    if (e.isSymbolicLink() || /^(?:node_modules|Limbo-Backend|data)$/i.test(e.name)) continue;
    const p = path.join(dir,e.name);
    if (e.isDirectory()) walk(p,out); else if(e.isFile() && /\.pak$/i.test(e.name)) out.push(p);
  }
}
const root = process.argv[2];
if (!root) { console.error('Usage: node tools/legacy-feature-audit.js <original Content directory or pak> [output JSON]'); process.exit(1); }
const dest = path.resolve(process.argv[3] || 'OT65-Legacy-Feature-Audit.json');
if (/(?:^|[\\/])Limbo-Backend[\\/]data(?:[\\/]|$)/i.test(dest)) throw Error('Protected directory is off limits');
const paks = []; if (fs.statSync(root).isDirectory()) walk(root,paks); else if (/\.pak$/i.test(root)) paks.push(root);
const report = {schema:1,note:'Asset names are evidence only, not proof of working gameplay or compatibility.',paks:[],errors:[],candidates:Object.fromEntries(Object.keys(categories).map(k=>[k,[]]))};
const seen = new Set();
for(const pak of paks.sort()) {
  // Reuse the version-3 index parser; it verifies the index SHA-1 and never extracts assets.
  const r = spawnSync(process.execPath,[path.join(__dirname,'pak.js'),'list',pak],{encoding:'utf8',maxBuffer:64*1024*1024,windowsHide:true});
  if(r.error || r.status!==0) {report.errors.push({pak,error:String(r.error||r.stderr||'PAK list failed').slice(0,1000)});continue;}
  const lines=r.stdout.split(/\r?\n/); const header=lines.shift(); let entries=0;
  for(const line of lines){if(!line)continue;const [asset,size,compression]=line.split('\t');if(!asset||!size)continue;entries++;
    const normalized=asset.replace(/\\/g,'/');const key=normalized.toLowerCase();if(seen.has(key))continue;seen.add(key);
    for(const [kind,re] of Object.entries(categories))if(re.test(normalized))report.candidates[kind].push({asset:normalized,pak,size:Number(size),compression});
  }
  report.paks.push({pak,header,entries});
}
report.uniqueEntries=seen.size;report.counts=Object.fromEntries(Object.entries(report.candidates).map(([k,v])=>[k,v.length]));
if(!paks.length||!report.paks.length){console.error('No readable original PAK indexes found. Point the tool at FortniteGame\\Content or its Paks directory.');process.exit(2);}
if(fs.existsSync(dest))throw Error('Output already exists; choose a fresh report filename');
fs.writeFileSync(dest,JSON.stringify(report,null,2));
console.log(JSON.stringify({output:dest,entries:report.uniqueEntries,counts:report.counts,errors:report.errors.length},null,2));
