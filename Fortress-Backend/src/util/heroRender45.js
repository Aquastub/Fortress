// Runtime observations live next to the DLL, not in player profiles. An observed
// alternate body is conservatively reserved by the owning hero as well as its
// assigned body; a variant known to substitute another body is not recruited.
const fs = require('node:fs');
const path = require('node:path');
const pairs = require('./heroPairCatalog.json');
const raw = require('./heroRaw43.json');
const bodyMeshes = require('./heroBodyMeshes45.json');
const lower = value => String(value || '').toLowerCase();
const meshFamily = new Map(Object.entries(bodyMeshes).map(([body, mesh]) => [lower(mesh), lower(body)]));
for (const [id, r] of Object.entries(raw)) {
    const body = pairs[r.fallback]?.[0];
    if (body) meshFamily.set(lower(r.mesh.split('.').pop()), lower(body));
}
const family = id => pairs[id] ? lower(pairs[id][0]) : null;
const baseId = id => id.replace(/__a\d+$/, '');
const assetName = /^[a-zA-Z0-9_]{1,256}$/;
function parse(text) {
    const records = new Map();
    for (const line of String(text).split(/\r?\n/)) {
        const [requested, resolved, mesh, ...rest] = line.split('|');
        if (rest.length || !Object.hasOwn(pairs, requested) || (resolved !== 'native' && !Object.hasOwn(pairs, resolved)) || !assetName.test(mesh || '')) continue;
        const actual = meshFamily.get(lower(mesh)) || `mesh:${lower(mesh)}`;
        const expected = family(requested);
        const resolvedFamily = family(resolved);
        const rawMesh = raw[requested]?.mesh.split('.').pop();
        const mismatched = actual !== expected || resolvedFamily !== expected || (rawMesh && (requested !== resolved || lower(rawMesh) !== lower(mesh)));
        const record = records.get(requested) || {families: new Set(), resolved: new Set(), mismatched: false, crossBody: false};
        record.resolved.add(resolved);
        record.families.add(actual); if (resolvedFamily) record.families.add(resolvedFamily);
        record.mismatched ||= Boolean(mismatched);
        record.crossBody ||= actual !== expected || (resolvedFamily !== null && resolvedFamily !== expected);
        records.set(requested, record);
    }
    return records;
}
function read(file = process.env.OT65_HERO_RENDER_REPORT || path.resolve(__dirname, '../../../out/hero-render55.txt')) {
    try { return parse(fs.readFileSync(file, 'utf8')); } catch { return new Map(); }
}
// If one member of a family has already substituted a different body, only
// allow confirmed working members of that family. Untried cosmetic aliases
// cannot repeatedly discover the same bad fallback.
function unsafeFamilies(records) {
    const result = new Map();
    for (const [id, record] of records) if (record.crossBody) {
        const key = family(id);
        if (!result.has(key)) result.set(key, new Set());
        for (const actual of record.families) result.get(key).add(actual);
    }
    return result;
}
function occupied(used, records, unsafe = unsafeFamilies(records)) {
    const result = new Set();
    for (const id of used) {
        const key = family(id); if (key) result.add(key);
        const exact = records.get(id), base = records.get(baseId(id));
        for (const observed of [exact, base]) {
            for (const actual of observed?.families || []) if (actual) result.add(actual);
        }
        // An older, unobserved alias in an unsafe family may render the same
        // fallback. Reserve those known alternatives until it is inspected.
        if (!exact) for (const actual of unsafe.get(key) || []) result.add(actual);
    }
    return result;
}
function eligible(id, occupied, records, unsafe = unsafeFamilies(records)) {
    const key = family(id), exact = records.get(id), base = records.get(baseId(id));
    if (!key || occupied.has(key) || exact?.mismatched || base?.mismatched) return false;
    return !unsafe.has(key) || (!!exact && !exact.mismatched);
}
function eligibleExact(id, occupied, records) {
    const key = family(id);
    return !!key && !occupied.has(key) && !records.get(id)?.mismatched;
}
module.exports = {family, meshFamily, parse, read, unsafeFamilies, occupied, eligible, eligibleExact};
