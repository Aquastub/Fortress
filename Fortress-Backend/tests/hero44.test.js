const { test } = require('node:test');
const assert = require('node:assert/strict');
const v = require('../src/util/heroVariants');
const create = require('../src/routes/mcp/client/CreateHero');
const deleteHero = require('../src/routes/mcp/client/DeleteHero');
const { withProfileOperation } = require('../src/util/profileOperationLock');
const pairs = require('../src/util/heroPairCatalog.json');
const accessories = require('../src/util/heroAccessories42.json');
const defaults = require('../src/util/heroHeadDefaults44.json');
const raw = require('../src/util/heroRaw43.json');
const groups = ['commando', 'constructor', 'ninja', 'outlander'];
const template = 'Hero.class_commando';
const gender = 2;
const item = id => ({ templateId: template, attributes: { gender, ot65_variant: id }, quantity: 1 });
const profile = items => ({ items, stats: { attributes: {} }, markModified() {}, async save() { this.saved = (this.saved || 0) + 1; } });
const request = () => ({ body: { heroName: 'Alex', heroTemplateId: template, gender }, mcp: { profileChanges: [] } });
const noError = { status(n) { throw Error('unexpected status ' + n); } };
for (const c of groups) for (const g of [1, 2]) test(`${c}/${g}: all appearance tiers, exhaustion, and reuse only after removal`, () => {
    const t = 'Hero.class_' + c, pool = v.pool(t, g), total = new Set(pool.map(id=>v.recruitmentKey(id))).size;
    const bodyCount = new Set(pool.map(v.modelFamily)).size;
    const pairCount = new Set(pool.map(id=>v.recruitmentPair(id,new Map()))).size;
    const used = new Set(), keys = new Set(), bodies = new Set(), headBodyPairs = new Set();
    for (let i = 0; i < total; ++i) {
        const id = v.pickUnused(t, g, used, n => (i * 17 + 3) % n, new Map());
        assert.ok(pool.includes(id));
        const key=v.recruitmentKey(id), pair=v.recruitmentPair(id,new Map());
        assert.ok(!keys.has(key), id);
        if(i<bodyCount)assert.ok(!bodies.has(v.modelFamily(id)),id);
        if(i<pairCount)assert.ok(!headBodyPairs.has(pair),id);
        used.add(id); keys.add(key); bodies.add(v.modelFamily(id)); headBodyPairs.add(pair);
    }
    assert.equal(v.pickUnused(t, g, used,()=>0,new Map()), null);
    const removed = [...used][Math.floor(total / 2)];
    used.delete(removed);
    assert.equal(v.recruitmentKey(v.pickUnused(t, g, used,()=>0,new Map())), v.recruitmentKey(removed));
});
test('legacy aliases and redundant default swatches/accessories share one appearance', () => {
    const base = 'commando_1_MPR_M_Med_Soldier_Skinned_M_M_Head_01';
    const old = 'commando_1_M_M_Body_01_M_M_Head_01';
    assert.equal(v.appearanceKey(base), v.appearanceKey(old));
    assert.notEqual(v.appearanceKey(base), v.appearanceKey('commando_1_M_M_Body_01_M_M_Head_01__actual42'));
    let count = 0;
    for (const [id, part] of Object.entries(accessories)) {
        const [body, head] = pairs[id];
        if (part === defaults[head]?.skin || part === defaults[head]?.hair ||
            (body === 'F_SML_Outlander' && ['F_SML_Outlander_02_Backpack_01','F_SML_Outlander_02_Gauntlet_01'].includes(part)) ||
            (body === 'M_Sml_Ninja_04' && part === 'M_SML_Ninja_04_Backpack_01')) {
            assert.equal(v.appearanceKey(id), v.appearanceKey(id.replace(/__a\d+$/, ''))); ++count;
        }
    }
    assert.equal(count, 47);
});
test('exhaustion allows another recruit; removing the last owner frees an unused appearance', async () => {
    const used = new Set(), entries = {};
    let id;
    while ((id = v.pickUnused(template, gender, used, () => 0))) { used.add(id); entries['hero'+used.size] = item(id); }
    const p = profile(entries), before = structuredClone(p.items);
    await create.handle(request(), noError, p);
    assert.equal(p.saved,1);assert.equal(Object.keys(p.items).length,Object.keys(before).length+1);
    for(const [key,value] of Object.entries(before)) assert.deepEqual(p.items[key],value);
    const repeated=Object.entries(p.items).find(([key])=>!Object.hasOwn(before,key))[1];
    const release=Object.entries(before).find(([,hero])=>v.recruitmentKey(hero.attributes.ot65_variant)!==v.recruitmentKey(repeated.attributes.ot65_variant));
    assert.ok(release);
    const removed = release[1].attributes.ot65_variant;
    await deleteHero.handle({body:{heroId:release[0]},mcp:{profileChanges:[]}},noError,p);
    const remaining = new Set(Object.keys(p.items));
    await create.handle(request(), noError, p);
    const added = Object.entries(p.items).find(([key]) => !remaining.has(key))[1];
    assert.equal(v.recruitmentKey(added.attributes.ot65_variant),v.recruitmentKey(removed));
});
test('old unassigned heroes reserve plausible stock appearances and roster scanning is read-only', () => {
    const base = 'commando_2_F_Med_Soldier_01_F_Med_Head1';
    const items = { old: {templateId: template,attributes:{gender}}, other: {templateId:'Weapon.foo',attributes:{ot65_variant:base}}};
    const snapshot = structuredClone(items);
    const used = v.rosterVariants(items);
    assert.ok(used.has(base)); assert.notEqual(v.recruitmentKey(v.pickUnused(template,gender,used)),v.recruitmentKey(base));
    assert.deepEqual(items,snapshot);
    assert.equal(v.rosterVariants({other:items.other}).size,0);
});
test('raw opt-out reserves its known fallback while keeping old saved IDs', () => {
    const id = 'commando_2__raw43_SK_Female_Commando_Cine';
    const old = process.env.OT65_RAW_HEROES;
    try { process.env.OT65_RAW_HEROES='0'; const used=v.rosterVariants({a:item(id)}); assert.ok(used.has(id)); assert.ok(used.has(raw[id].fallback)); }
    finally { if(old===undefined)delete process.env.OT65_RAW_HEROES;else process.env.OT65_RAW_HEROES=old; }
});
test('profile lock serializes fresh reads and saves, including after rejected operations', async () => {
    let active = 0, stored = {}, runs = 0, blocked = 0;
    const run = () => withProfileOperation('account','profile0',async()=>{
        assert.equal(++active,1);
        try {
            const p=profile(structuredClone(stored));
            const req=request();req.body.heroTemplateId='Hero.class_constructor';req.body.gender=1;
            req.mcpError=(message,code)=>{assert.equal(code,409);++blocked;return 'blocked';};
            await create.handle(req,noError,p);
            await new Promise(resolve=>setImmediate(resolve));
            stored=structuredClone(p.items); ++runs;
        } finally { --active; }
    });
    await Promise.all(Array.from({length:12},run));
    assert.equal(runs,12); assert.equal(Object.keys(stored).length,12);assert.equal(blocked,0);
    assert.equal(new Set(Object.values(stored).map(h=>v.recruitmentKey(h.attributes.ot65_variant))).size,12);
    await assert.rejects(withProfileOperation('account','profile0',async()=>{throw Error('test');}));
    await run(); assert.equal(runs,13);assert.equal(blocked,0);
});
test('pre-existing duplicates retain their appearance reservation until the last owner retires, even after serialization', async () => {
    const retire = require('../src/routes/mcp/client/RetireHero');
    const base = 'commando_2_F_Med_Soldier_01_F_Med_Head1';
    const equivalent = v.pool(template,gender).find(id=>id!==base && v.appearanceKey(id)===v.appearanceKey(base));
    assert.ok(equivalent);
    const roster = profile({first:item(base), second:item(equivalent)});
    const reserved = v.pool(template,gender).filter(id=>v.recruitmentKey(id)!==v.recruitmentKey(base));
    const available = () => v.pickUnused(template,gender,new Set([...reserved,...v.rosterVariants(JSON.parse(JSON.stringify(roster.items)))]),()=>0);
    assert.equal(available(),null);
    await retire.handle({body:{heroId:'first'},mcp:{profileChanges:[]}},noError,roster);
    assert.equal(available(),null);
    await retire.handle({body:{heroId:'second'},mcp:{profileChanges:[]}},noError,roster);
    assert.equal(v.recruitmentKey(available()),v.recruitmentKey(base));
});
