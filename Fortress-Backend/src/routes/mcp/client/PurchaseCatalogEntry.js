const { getItem, generateAttributes } = require("../../../util/gameData");
const ProfileWrapper = require("../../../util/ProfileWrapper");
const catalog = require("../../../../common/catalog.json");

module.exports = {
    name: "PurchaseCatalogEntry",
    handle: async (req, res, profile) => {
        const { offerId, purchaseQuantity, currency, currencySubType } = req.body;
        if (!offerId) return res.status(400).send({ error: "Invalid request body" });
        const qty = purchaseQuantity ?? 1;
        if (!Number.isSafeInteger(qty) || qty < 1 || qty > 100) return res.status(400).send({error:"Invalid quantity"});
        // The client sends the expected total as "expectedTotalPrice"; accept "expectedPrice" too, just in case.
        const expected = req.body.expectedTotalPrice ?? req.body.expectedPrice;
        // todo: validate body some stuff might be optional (?)

        let offer;

        for (const storefront of require("../../../util/debugCurrency").debugCatalog(catalog,req).storefronts) {
            for (const item of storefront.catalogEntries) {
                if (typeof offerId === "string" && item.offerId.toLowerCase() === offerId.toLowerCase()) {
                    offer = item;
                    break;
                }
            }
        }

        if (!offer) return res.status(404).send({ error: "Offer not found" });

        const localDebug = require("../../../util/debugCurrency").enabled(req) && /\(Local debug\)$/.test(offer.title);
        const requestedPrice = offer.prices.find(p => (p.currencyType === currency || (localDebug && (currency === 'RealMoney' || currency === 'MtxCurrency' || currency === undefined))) && p.currencySubType === (currencySubType ?? ""));
        if (!requestedPrice) return res.status(400).send({ error: "Invalid currency" });

        const { itemGrants } = offer;
        if (requestedPrice.finalPrice === 0 && /\(Local debug\)$/.test(offer.title) && profile.profileId && profile.profileId !== "profile0") return res.status(403).send({error:"Debug grants require account profile"});

        const profileWrapper = new ProfileWrapper(profile);
        

        switch (requestedPrice.currencyType) {
            case "RealMoney":
                if (!localDebug || requestedPrice.finalPrice !== 0 || (expected !== 0 && expected !== undefined)) return res.status(400).send({error:"Invalid local debug purchase"});
                break;
            case "MtxCurrency":
                const cost = requestedPrice.finalPrice * qty;
                if (expected !== cost && !(cost === 0 && expected === undefined && require("../../../util/debugCurrency").enabled(req))) return res.status(400).send({ error: "Invalid price" });
                const userCurrency = profileWrapper.getMtx();
                if (userCurrency < cost) return res.status(400).send({ error: "Not enough currency" });
                
                if(cost>0) profileWrapper.removeMtx(cost, req.mcp.profileChanges);
                break;
            default:
                return res.status(400).send({ error: "Invalid currency" });
        }

        for (const itemGrant of itemGrants) {
            profileWrapper.addQuantity(itemGrant.templateId, itemGrant.quantity * qty, req.mcp.profileChanges);
        }

        await profile.save();
    }
};