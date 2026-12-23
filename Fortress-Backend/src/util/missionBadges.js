const {getItem}=require('./gameData');
// Only award badges whose original condition can be inferred from an actual reported victory.
// Time, score, health, build budget, files downloaded and other conditions require native telemetry.
const byGenerator={
 '1Gate':'gate_closedgate','2Gates':'gate_closed2gates','3Gates':'gate_closed3gates','4Gates':'gate_closed4gates',
 'DeliverTheGoods':'deliverthegoods_victory','LaunchTheRocket':'rocket_victory',
 'PowerTheStormShield':'powerthereactor_victory'
};
function victoryBadge(mission){
 const generator=String(mission?.missionGenerator||'').split('.').pop().replace(/^MissionGen_/,'').replace(/_C$/,'');
 const name=byGenerator[generator];if(!name)return null;
 const id='Badge.'+name;return getItem(id)?id:null;
}
module.exports={victoryBadge};
