const {test} = require('node:test');
const assert = require('node:assert/strict');
const world = require('../common/world_info.json');
const access = require('../src/util/regionAccess');
const stonewoodId = '33A2311D4AE64B361CCE27BC9F313C8B';
const outpostId = '6A5026B5E31B45D5A2E3E00F65000001';
const routes = new Map();
require('../src/routes/misc')({get(p,h){routes.set(p,h)},post(p,h){routes.set(p,h)}});
function assertOutpost(data) {
  const t = data.theaters.find(t=>t.uniqueId===stonewoodId);
  const m = data.missions.find(t=>t.theaterId===stonewoodId).availableMissions.find(m=>m.missionGuid===outpostId);
  assert.match(m.missionGenerator,/MissionGen_TheOutpost_PvE_01\./);
  assert.equal(m.missionDifficultyInfo.rowName,'TheaterStartZone1');
  const tile=t.tiles[m.tileIndex];
  assert.equal(tile.tileType,'Outpost');
  assert.equal(tile.requirements.personalPowerRating,0);
  assert.equal(tile.requirements.partyPowerRating,0);
  assert.equal(tile.difficultyWeightOverrides[0].difficultyInfo.rowName,'TheaterStartZone1');
  assert.equal(t.runtimeInfo.requirements.personalPowerRating,0);
}
test('world/info serves power-zero Stonewood outpost and fallback row',()=>{
  let body; routes.get('/fortnite/api/game/v2/world/info')({}, {writeHead(n){assert.equal(n,200)},write(s){body=JSON.parse(s)},end(){}});
  assertOutpost(body);
});
test('world/validate uses same starter difficulty and outpost generator',()=>{
  const t=world.theaters.find(t=>t.uniqueId===stonewoodId);
  let body; routes.get('/fortnite/api/game/v2/world/validate')({body:{theaterId:stonewoodId,theaterMissionId:outpostId,zoneThemeClass:t.tiles[0].zoneTheme,worldId:''}},{json(x){body=x}});
  assert.equal(body.zoneDifficultyInfo.rowName,'TheaterStartZone1');
  assert.match(body.missionGenerator,/MissionGen_TheOutpost_PvE_01\./);
});
test('later regions still require prior defenses and retain their outpost rows',()=>{
  assert.equal(access.maxRegion({items:{}}),1);
  const expected=['OutpostNormalZone1','Theater_Hard_Outpost1','Theater_Nightmare_Outpost1'];
  for(let i=1;i<=3;i++){
    const t=world.theaters[i];
    const m=world.missions.find(x=>x.theaterId===t.uniqueId).availableMissions.find(x=>/MissionGen_TheOutpost/.test(x.missionGenerator));
    assert.equal(m.missionDifficultyInfo.rowName,expected[i-1]);
    assert.equal(t.tiles[m.tileIndex].difficultyWeightOverrides[0].difficultyInfo.rowName,expected[i-1]);
    assert.equal(t.runtimeInfo.requirements.personalPowerRating,[15,40,70][i-1]);
  }
});
