// A short-lived, per-account mailbox for authenticated chat commands. No disk
// writes, no profile changes, no arbitrary code or animation paths from chat.
const commands = new Map();
const TTL = 20000;
let sequence = 0;
function prune(now){for(const [id,entry] of commands)if(now-entry.at>TTL)commands.delete(id);}
function submit(account, text, now=Date.now()){
    const kind = typeof text === 'string' ? text.trim().toLowerCase() : '';
    if (!/^[0-9a-f]{32}$/.test(account || '') || !['/dance','/ridethepony'].includes(kind)) return false;
    prune(now);
    commands.set(account,{token:`${now}-${++sequence}`,kind:kind.slice(1),at:now});
    return true;
}
function peek(account, now=Date.now()){
    prune(now);
    return commands.get(account) || null;
}
module.exports={submit,peek};
