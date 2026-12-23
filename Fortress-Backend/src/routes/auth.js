const UserModel = require('../model/user');
const { createClient, createToken, createAccess, getTokenById, deleteToken, DateAddHours, createRefresh, getTokenByToken } = require('../util/token');
const jwt = require('jsonwebtoken');
const bcrypt = require('bcrypt');
const ProfileModel = require('../model/profile');
const quests = require('../util/quests');
const { getAllItems, generateAttributes, getItem, getItemsStartingWith } = require('../util/gameData');
const ProfileWrapper = require('../util/ProfileWrapper');
const homebase = require('../util/homebase');
const tutorial = require('../util/tutorial');
const starter = require('../util/starter');
const outposts = require('../util/outposts');

// How much wood, stone and metal a new account (and so its first mission) starts with.
const kStartingMaterial = 0;

const createUser = async (username, password, isDedicated = false) => {
    const user = new UserModel({
        accountId: crypto.randomUUID().replace(/-/ig, ""),
        username,
        password: await bcrypt.hash(password, 10),
        isDedicated,
    });
    await user.save();

    return user;
};

const createProfiles = async (user) => {
    const profile0 = new ProfileModel({ accountId: user.accountId, profileId: "profile0" });
    const wrapper = new ProfileWrapper(profile0);

    // Online Test 6.5 tutorial start: these persistent account resources fund the
    // first Hero HQ construction (Military HQ for Soldier or Tech Lab for Ninja).
    // Grant them only while creating a fresh profile, never on ordinary logins.
    wrapper.addQuantity("AccountResource.poweritemdata", 500); // Gold
    wrapper.addQuantity("AccountResource.manufacturingpartsitemdata", 500); // Building Parts
    wrapper.addQuantity("AccountResource.constructionplans_class", 1); // Hero Building Construction Plan

    const guid = quests.addQuest(profile0, "Quest.homebaseonboarding");
    profile0.items[guid].attributes.completion_hbonboarding_completezone = 1;
    profile0.items[guid].attributes.completion_hbonboarding_watchsatellitecine = 1;

    quests.addQuest(profile0, "Quest.outpostquest_t1_l1");
    

    // TODO: look into buildings more, i doubt each one is suppose to be added like this
    getAllItems("MyFortBuilding").forEach(item => {
        const attributes = generateAttributes(item.templateId);
        attributes.buildingState = "CanBuild";

        if (item.Name === "Building_CommandCenter") {
            attributes.level = 1;
            attributes.buildingState = "Idle";
        }

        wrapper.addItem({
            templateId: item.templateId,
            attributes: attributes,
            quantity: 1
        });
    })

    // Wood, stone and metal are what a mission starts you with (the loadout sends the account's stack as the zone's
    // stock), so a new account starts with kStartingMaterial of each and has to harvest the rest. Everything else
    // under Resource keeps the usual big stack.
    // Vanilla start: no free currency, schematics, survivors, traps, ingredients, tokens or weapons.
    // Wood, stone and metal exist as empty stacks so the zone can bill placements against them.
    getAllItems("Resource").filter(item => /^Resource\.(Wood|Stone|Metal)ItemData$/i.test(item.templateId)).forEach(item => {
        wrapper.addItem({
            templateId: item.templateId,
            attributes: generateAttributes(item.templateId),
            quantity: kStartingMaterial
        })
    })

    // Build materials the client shows in a zone come from the campaign profile. Zone-tier (T01) building pieces are
    // seeded at 1 so placing them costs material; higher tiers stay out until the player unlocks/crafts them.
    getAllItems("ItemData").filter(item => /^ItemData\.(Wall|Floor|Stairs|Roof|Cone)_/.test(item.templateId)).forEach(item => {
        const tier = (item.templateId.match(/_T(\d+)$/) || [])[1];
        if (tier !== "01") return;
        wrapper.addItem({
            templateId: item.templateId,
            attributes: generateAttributes(item.templateId),
            quantity: 1
        })
    })


    // Ammo crafting schematics, so new accounts can craft ammo.
    starter.ensureAmmoSchematics(profile0);
    if (!user.isDedicated) starter.ensureStarterStock(profile0);

    // Every outpost starts established (level 1), so the outpost screen opens and things that need one can be built.
    outposts.seed(profile0);

    // Vanilla: homebase stays at level 1 (only the Command Center is built); the tutorial builds the rest.
    await profile0.save();
    outposts.seeded(profile0);

    const theater0 = new ProfileModel({ accountId: user.accountId, profileId: "theater0" });
    await theater0.save();
}

// Accounts made before ammo schematics were granted get them on their next login.
const backfillStarter = async (user) => {
    if (user.isDedicated) return;
    const profile = await ProfileModel.findOne({ accountId: user.accountId, profileId: "profile0" });
    if (!profile) return;
    if (starter.ensureAmmoSchematics(profile)) {
        profile.markModified("items");
        profile.rvn += 1;
        await profile.save();
    }

    // Accounts made before the outposts were seeded get them here.
    await outposts.ensure(profile);
};

module.exports = (app) => {
    app.post('/account/api/oauth/token', async (req, res) => {
        let clientId;
        try {
            clientId = Buffer.from(req.headers.authorization.split(" ")[1], "base64").toString("utf-8").split(":")
            if (!clientId[1]) throw new Error("invalid client id");

            clientId = clientId[0];
        } catch {
            return res.status(400).send("invalid client id");
        }

        switch (req.body.grant_type) {
            case "exchange_code": 
                if (process.env.DEDICATED_EXCHANGE_CODE !== req.body.exchange_code) return res.status(401).json({ error: "invalid_auth" });

                req.user = await UserModel.findOne({ username: "DedicatedServer" }).lean();

                if (!req.user) {
                    req.user = await createUser("DedicatedServer", process.env.DEDICATED_EXCHANGE_CODE, true);
                    await createProfiles(req.user);
                }
                break;
            case "client_credentials":
                const ip = req.ip;

                const clientToken = await getTokenById("client", ip);
                if (clientToken) await deleteToken("client", ip);

                const token = await createClient(clientId, req.body.grant_type, ip, 4); // expires in 4 hours
                const decodedClient = jwt.decode(token);

                res.json({
                    access_token: `eg1~${token}`,
                    expires_in: Math.round(((DateAddHours(new Date(decodedClient.creation_date), decodedClient.hours_expire).getTime()) - (new Date().getTime())) / 1000),
                    expires_at: DateAddHours(new Date(decodedClient.creation_date), decodedClient.hours_expire).toISOString(),
                    token_type: "bearer",
                    client_id: clientId,
                    internal_client: true,
                    client_service: "fortnite"
                });
                return;
            case "password":
                const email = req.body.username;
                const password = req.body.password;
                if (!email || !password) return res.status(400).json({ error: "invalid_request" });

                const username = email.split("@")[0];

                req.user = await UserModel.findOne({ username });

                if (!req.user) {
                    req.user = await createUser(username, password);
                    await createProfiles(req.user);
                }

                if (email.endsWith("@reset.me")) {
                    await ProfileModel.deleteMany({ accountId: req.user.accountId });
                    await createProfiles(req.user);
                }

                if (!await bcrypt.compare(password, req.user.password)) return res.status(401).json({ error: "invalid_auth" });
                await backfillStarter(req.user);
                await tutorial.applyChoice(req, req.user);
                break;
            case "refresh_token":
                if (!req.body.refresh_token) return res.status(400).json({ error: "invalid_request" });

                const refresh_token = req.body.refresh_token;
                const refreshToken = await getTokenByToken(refresh_token);

                try {
                    if (!refreshToken) throw new Error("Refresh token invalid.");
                    const decodedRefreshToken = jwt.decode(refresh_token.replace("eg1~", ""));

                    if (DateAddHours(new Date(decodedRefreshToken.creation_date), decodedRefreshToken.hours_expire).getTime() <= new Date().getTime()) {
                        throw new Error("Expired refresh token.");
                    }
                } catch {
                    if (refreshToken) await deleteToken("refresh", refreshToken.identifier);
                    return res.status(401).json({ error: "failed_refresh" });
                }

                req.user = await UserModel.findOne({ accountId: refreshToken.identifier }).lean();
                if (req.user) await backfillStarter(req.user);
                if (req.user) await tutorial.applyChoice(req, req.user);
                break;
            default:
                return res.status(400).json({ error: "invalid_request" });
        }

        if (!req.user) return res.status(401).json({ error: "invalid_auth" });
        require("../util/localSession").remember(req);

        const deviceId = crypto.randomUUID().replace(/-/ig, "");

        await deleteToken("refresh", req.user.accountId);
        await deleteToken("access", req.user.accountId);

        let accessToken = await createAccess(req.user, clientId, req.body.grant_type, deviceId, 8); // expires in 8 hours
        // 30 days: "Remember me" saves this token and logs in with it on the next start, however long after.
        let refreshToken = await createRefresh(req.user, clientId, req.body.grant_type, deviceId, 24 * 30);

        const decodedAccess = jwt.decode(accessToken);
        const decodedRefresh = jwt.decode(refreshToken);

        res.json({
            access_token: `eg1~${accessToken}`,
            expires_in: Math.round(((DateAddHours(new Date(decodedAccess.creation_date), decodedAccess.hours_expire).getTime()) - (new Date().getTime())) / 1000),
            expires_at: DateAddHours(new Date(decodedAccess.creation_date), decodedAccess.hours_expire).toISOString(),
            token_type: "bearer",
            refresh_token: `eg1~${refreshToken}`,
            refresh_expires: Math.round(((DateAddHours(new Date(decodedRefresh.creation_date), decodedRefresh.hours_expire).getTime()) - (new Date().getTime())) / 1000),
            refresh_expires_at: DateAddHours(new Date(decodedRefresh.creation_date), decodedRefresh.hours_expire).toISOString(),
            account_id: req.user.accountId,
            client_id: clientId,
            internal_client: true,
            client_service: "fortnite",
            displayName: req.user.username,
            app: "fortnite",
            in_app_id: req.user.accountId,
            device_id: deviceId
        });
    });

    app.get("/account/api/oauth/verify", async (req, res) => {
        const token = req.headers.authorization.replace("bearer ", "");
        const decodedToken = jwt.decode(token.replace("eg1~", ""));

        const serverToken = await getTokenByToken(token);
        if (!serverToken) return res.status(401).json({ error: "invalid_token" });

        if (DateAddHours(new Date(decodedToken.creation_date), decodedToken.hours_expire).getTime() <= new Date().getTime()) {
            await deleteToken(serverToken.type, serverToken.identifier);
            return res.status(401).json({ error: "expired_token" });
        }

        const verification = {
            token,
            session_id: decodedToken.jti,
            token_type: "bearer",
            client_id: decodedToken.clid,
            internal_client: true,
            client_service: "fortnite",
            expires_in: Math.round(((DateAddHours(new Date(decodedToken.creation_date), decodedToken.hours_expire).getTime()) - (new Date().getTime())) / 1000),
            expires_at: DateAddHours(new Date(decodedToken.creation_date), decodedToken.hours_expire).toISOString(),
            auth_method: decodedToken.am,
            app: "fortnite",
            device_id: decodedToken.dvid
        }

        if (serverToken.type === "access" || serverToken.type === "refresh") {
            const user = await UserModel.findOne({ accountId: serverToken.identifier }).lean();
            if (user) {
                verification.account_id = user.accountId;
                verification.display_name = user.username;
                verification.in_app_id = user.accountId;
            }
        };

        res.json(verification);
    });

    app.delete("/account/api/oauth/sessions/kill", (req, res) => {
        res.status(204).send();
    });

    app.delete("/account/api/oauth/sessions/kill/:token", async (req, res) => {
        const token = req.params.token;

        const accessToken = await getTokenByToken(token);

        if (accessToken) {
            require("../util/localSession").forget(accessToken.identifier);
            await deleteToken("refresh", accessToken.identifier);
            await deleteToken("access", accessToken.identifier);
        }


        const clientToken = await getTokenByToken(token);
        if (clientToken) await deleteToken("client", clientToken.identifier);

        res.status(204).end();
    });
};
