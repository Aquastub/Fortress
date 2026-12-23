// In-memory binding for the offline client when its frontend has no player-state net ID.
const accounts=new Map();const WINDOW=30*60*1000;
const loopback=req=>['127.0.0.1','::1','::ffff:127.0.0.1'].includes(req?.socket?.remoteAddress);
function remember(req,now=Date.now()){const a=req?.user;if(loopback(req)&&a&&!a.isDedicated&&/^[a-f0-9]{32}$/.test(a.accountId||''))accounts.set(a.accountId,now);}
function active(req,now=Date.now()){if(!loopback(req))return '';for(const [id,t] of accounts)if(now-t>WINDOW)accounts.delete(id);return accounts.size===1?accounts.keys().next().value:'';}
function forget(id){accounts.delete(id);}
module.exports={remember,active,forget};
