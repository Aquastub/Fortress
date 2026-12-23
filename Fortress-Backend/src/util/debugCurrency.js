// Offline restoration only. Never contacts a payment provider; only four local catalog packs.
const enabled = req => process.env.OT65_DEBUG_VBUCKS === '1' && ['127.0.0.1','::1','::ffff:127.0.0.1'].includes(req?.socket?.remoteAddress);
function debugOffer(offer) {
    const m=Object.fromEntries((offer.metaInfo||[]).map(x=>[x.key,x.value]));
    const qty=Number(m.MtxQuantity),bonus=Number(m.MtxBonus||0);
    if(!Number.isSafeInteger(qty)||qty<=0||qty>100000||!Number.isSafeInteger(bonus)||bonus<0||bonus>qty||!offer.prices.some(p=>p.currencyType==='RealMoney'))return offer;
    return {...offer, title:`${offer.title} (Local debug)`,prices:[{currencyType:'RealMoney',currencySubType:'',regularPrice:0,finalPrice:0,basePrice:0,saleExpiration:'9999-12-31T23:59:59.999Z'}],appStoreId:[...(offer.appStoreId||[])],itemGrants:[{templateId:'Currency.mtxcomplimentary',quantity:qty}]};
}
function debugCatalog(catalog,req){if(!enabled(req))return catalog;return {...catalog,storefronts:catalog.storefronts.map(s=>s.name==='CurrencyStorefront'?{...s,catalogEntries:s.catalogEntries.map(debugOffer)}:s)};}
function packs(catalog,req){return enabled(req)?debugCatalog(catalog,req).storefronts.find(s=>s.name==='CurrencyStorefront')?.catalogEntries||[]:[];}
// Older desktop clients query bulk offers separately from storefront catalog. Only return the local debug packs.
function bulkOffers(catalog,req){const raw=req.query?.offers??req.query?.offerIds??'';const ids=new Set((Array.isArray(raw)?raw: [raw]).flatMap(x=>String(x).split(',')).filter(Boolean).map(x=>x.toLowerCase()));return Object.fromEntries(packs(catalog,req).filter(o=>!ids.size||ids.has(o.offerId.toLowerCase())||o.appStoreId.some(x=>x&&ids.has(x.toLowerCase()))).flatMap(o=>{const entry={...o,id:o.offerId,namespace:'fn',status:'ACTIVE',isFree:true,price:{totalPrice:{discountPrice:0,originalPrice:0,currencyCode:'USD',currencyInfo:{decimals:2}}}};return [[o.offerId,entry],...o.appStoreId.filter(Boolean).filter(x=>ids.has(x.toLowerCase())).map(x=>[x,{...entry,id:x}])];}));}
module.exports={enabled,debugOffer,debugCatalog,packs,bulkOffers};
