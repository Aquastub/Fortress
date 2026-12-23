// The local database hydrates a fresh copy for each read, and saves the whole
// record. Serialize MCP read/modify/save operations for each account/profile.
const tails = new Map();
async function withProfileOperation(accountId, profileId, operation) {
    const key = JSON.stringify([accountId, profileId]);
    const previous = tails.get(key) || Promise.resolve();
    let release;
    const current = new Promise(resolve => { release = resolve; });
    tails.set(key, current);
    await previous;
    try {
        return await operation();
    } finally {
        release();
        if (tails.get(key) === current) tails.delete(key);
    }
}
module.exports = { withProfileOperation };
