// Read-only log review, with explicitly requested exact pair changes in out/ only.
const fs=require('fs');
const path=require('path');
const root=path.resolve(__dirname,'..');
const file=path.join(root,'out','hero-pair-exclusions.txt');
const log=path.join(root,'out','gameserver.log');
const catalog=require('../Limbo-Backend/src/util/heroPairCatalog.json');
const {parsePairs,validName}=require('../Limbo-Backend/src/util/heroPairPolicy');
const cmd=process.argv[2]||'--list';
if(cmd==='--list'){
    try {
        const lines=fs.readFileSync(log,'utf8').split(/\r?\n/);
        for(const line of lines){
            // U28 and U29 both log the actual applied head and body, including fallbacks.
            if(/hero29: (preview|assembled) variant=|hero28: (preview|assembled) .* head=.* body=/.test(line)) console.log(line);
        }
    } catch(e) {console.error('No out/gameserver.log found. Select the affected hero in-game first.');process.exitCode=1;}
} else if(cmd==='--exclude'||cmd==='--allow'){
    const [body,head]=process.argv.slice(3);
    if(!body||!head||!validName(body)||!validName(head)||!Object.values(catalog).some(p=>p[0]===body&&p[1]===head)){
        console.error('Use an exact body/head pair from the catalog. No wildcards or broad exclusions.');process.exitCode=1;
    } else {
        let pairs=new Set();try{pairs=parsePairs(fs.readFileSync(file,'utf8'));}catch(e){if(e.code!=='ENOENT')throw e;}
        const key=body+'|'+head;
        if(cmd==='--exclude')pairs.add(key);else pairs.delete(key);
        fs.writeFileSync(file,[...pairs].sort().map(p=>p+'\n').join(''),'utf8');
        console.log(`${cmd==='--exclude'?'Excluded':'Allowed'} exact pair: ${body} + ${head}. Restart game and backend.`);
    }
} else {console.error('Usage: node tools/hero-pair-review.js [--list | --exclude BODY HEAD | --allow BODY HEAD]');process.exitCode=1;}
