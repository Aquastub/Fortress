// Reads and writes UE 4.12 pak files (version 3), enough for config overrides.
//
//   node pak.js list <pak>
//   node pak.js extract <pak> <path in pak> <output file>
//   node pak.js create <output pak> <path in pak>=<local file> [...]
//
// Layout (version 3): each file's data is preceded by a copy of its entry header (offset field 0); the index is
// the mount point, the entry count and (filename, entry) pairs; the 44-byte footer is magic, version, index
// offset and size, and the SHA-1 of the index. `create` writes uncompressed entries, like Mercury's patch pak.
const crypto = require('crypto');
const fs = require('fs');
const zlib = require('zlib');

const kMagic = 0x5A6F12E1;
const kVersion = 3;
const kFooterSize = 44;
const kMountPoint = '../../../';

const sha1 = (buf) => crypto.createHash('sha1').update(buf).digest();

function writeFString(parts, text) {
    const len = Buffer.alloc(4);
    len.writeInt32LE(text.length + 1);
    parts.push(len, Buffer.from(text + '\0', 'latin1'));
}

function entryHeader(offset, size, hash) {
    const b = Buffer.alloc(53);
    b.writeBigInt64LE(BigInt(offset), 0);
    b.writeBigInt64LE(BigInt(size), 8);   // Size
    b.writeBigInt64LE(BigInt(size), 16);  // UncompressedSize
    b.writeInt32LE(0, 24);                // CompressionMethod: none
    hash.copy(b, 28);
    b.writeUInt8(0, 48);                  // bEncrypted
    b.writeUInt32LE(0, 49);               // CompressionBlockSize
    return b;
}

// Reads `length` bytes at `position` of an open file (paks can be far bigger than memory, so never whole).
function readAt(fd, position, length) {
    const buf = Buffer.alloc(length);
    let done = 0;
    while (done < length) {
        const n = fs.readSync(fd, buf, done, length - done, position + done);
        if (n === 0) throw new Error('unexpected end of file');
        done += n;
    }
    return buf;
}

function readIndex(fd) {
    const fileSize = fs.fstatSync(fd).size;
    const footer = readAt(fd, fileSize - kFooterSize, kFooterSize);
    if (footer.readUInt32LE(0) !== kMagic) throw new Error('not a pak file (bad magic)');
    const version = footer.readInt32LE(4);
    const indexOffset = Number(footer.readBigInt64LE(8));
    const indexSize = Number(footer.readBigInt64LE(16));
    const index = readAt(fd, indexOffset, indexSize);
    if (!sha1(index).equals(footer.subarray(24, 44))) throw new Error('index hash does not match the footer');
    let pos = 0;
    const readFString = () => {
        const len = index.readInt32LE(pos);
        pos += 4;
        if (len < 0) {
            const s = index.toString('utf16le', pos, pos - len * 2 - 2);
            pos += -len * 2;
            return s;
        }
        const s = index.toString('latin1', pos, pos + Math.max(0, len - 1));
        pos += len;
        return s;
    };
    const mount = readFString();
    const count = index.readInt32LE(pos);
    pos += 4;
    const entries = [];
    for (let i = 0; i < count; i++) {
        const name = readFString();
        const e = {
            name,
            offset: Number(index.readBigInt64LE(pos)),
            size: Number(index.readBigInt64LE(pos + 8)),
            uncompressedSize: Number(index.readBigInt64LE(pos + 16)),
            compression: index.readInt32LE(pos + 24),
            blocks: [],
        };
        pos += 48;
        if (e.compression !== 0) {
            const n = index.readInt32LE(pos);
            pos += 4;
            for (let k = 0; k < n; k++, pos += 16)
                e.blocks.push([Number(index.readBigInt64LE(pos)), Number(index.readBigInt64LE(pos + 8))]);
        }
        pos += 5;  // bEncrypted, CompressionBlockSize
        entries.push(e);
    }
    return { version, mount, entries };
}

function readEntry(fd, e) {
    if (e.compression === 0) {
        const headerSize = 53;
        return readAt(fd, e.offset + headerSize, e.size);
    }
    // version 3 block offsets are absolute; blocks are zlib streams
    return Buffer.concat(e.blocks.map(([start, end]) => zlib.inflateSync(readAt(fd, start, end - start))));
}

function create(outPath, files) {
    const parts = [];
    let offset = 0;
    const indexParts = [];
    writeFString(indexParts, kMountPoint);
    const count = Buffer.alloc(4);
    count.writeInt32LE(files.length);
    indexParts.push(count);
    for (const { pakPath, data } of files) {
        const hash = sha1(data);
        const header = entryHeader(0, data.length, hash);
        parts.push(header, data);
        writeFString(indexParts, pakPath);
        indexParts.push(entryHeader(offset, data.length, hash));
        offset += header.length + data.length;
    }
    const index = Buffer.concat(indexParts);
    const footer = Buffer.alloc(kFooterSize);
    footer.writeUInt32LE(kMagic, 0);
    footer.writeInt32LE(kVersion, 4);
    footer.writeBigInt64LE(BigInt(offset), 8);
    footer.writeBigInt64LE(BigInt(index.length), 16);
    sha1(index).copy(footer, 24);
    fs.writeFileSync(outPath, Buffer.concat([...parts, index, footer]));
}


// Export complete Vorbis Ogg streams from original SoundWave packages. The game archive is read-only.
const path = require('path');
function oggCRC(buf) {
    let crc=0;
    for(let i=0;i<buf.length;i++) {
        const b=(i>=22&&i<26)?0:buf[i];
        crc=(crc^(b<<24))>>>0;
        for(let j=0;j<8;j++) crc=((crc<<1)^((crc&0x80000000)?0x04c11db7:0))>>>0;
    }
    return crc;
}
function vorbisStreams(buf) {
    const found=[];
    for(let start=buf.indexOf('OggS'); start>=0; start=buf.indexOf('OggS',start+1)) {
        let p=start, serial=null, seq=null, complete=false;
        while(p+27<=buf.length && buf.toString('ascii',p,p+4)==='OggS' && buf[p+4]===0) {
            const flags=buf[p+5], n=buf[p+26];
            if(p+27+n>buf.length) break;
            let payload=0;
            for(let i=0;i<n;i++) payload+=buf[p+27+i];
            const body=p+27+n,end=body+payload;
            if(end>buf.length) break;
            const s=buf.readUInt32LE(p+14), q=buf.readUInt32LE(p+18);
            if(serial===null) {
                if(!(flags&2)||payload<7||buf[body]!==1||buf.toString('ascii',body+1,body+7)!=='vorbis') break;
                serial=s;seq=q;
            } else if(s!==serial||q!==((seq+1)>>>0)||(flags&2)) break;
            seq=q;
            if(oggCRC(buf.subarray(p,end))!==buf.readUInt32LE(p+22)) break;
            p=end;
            if(flags&4){complete=true;break;}
        }
        if(complete){found.push(buf.subarray(start,p));start=p-1;}
    }
    return found;
}
function esc(s){return s.replace(/[&<>"']/g,x=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[x]));}
function run(arg,dest) {
    if(!arg) throw Error('Usage: node OT65_Announcer_Preview.js <OT6.5 exe, Content folder, or pak> [output folder]');
    const paks=/\.pak$/i.test(arg)?[path.resolve(arg)]:[path.join(/\.exe$/i.test(arg)?path.resolve(path.dirname(arg),'..','..','Content'):path.resolve(arg),'Paks','FortniteGame-WindowsClient.pak')];
    const output=path.resolve(dest||'OT65-Announcer-Audio');
    fs.mkdirSync(output,{recursive:true});
    const rows=[],missing=[];
    for(const pakPath of paks){
        const fd=fs.openSync(pakPath,'r');
        try {
            const index=readIndex(fd);
            if(index.version!==3) throw Error('Expected OT6.5 version-3 pak.');
            const candidates=index.entries.filter(e=>/\/Sounds\/Fort_Human_VO\/Announcer\/annc_M_[^/]+\.uasset$/i.test(e.name)&&!/\/L10N\//i.test(e.name)&&!/cue\.uasset$/i.test(e.name));
            for(const e of candidates) {
                const name=path.posix.basename(e.name,'.uasset');
                if(!/^[A-Za-z0-9_]+$/.test(name)) {missing.push({name,reason:'unexpected filename'});continue;}
                try{
                    const bytes=readEntry(fd,e);
                    if(bytes.length!==e.uncompressedSize)throw Error('entry length mismatch');
                    const streams=vorbisStreams(bytes);
                    if(!streams.length){missing.push({name,reason:'no complete CRC-valid embedded Vorbis stream'});continue;}
                    // Export only complete streams; some cooked waves may contain multiple platforms.
                    streams.forEach((s,i)=>{
                        const filename=name+(streams.length>1?'_'+(i+1):'')+'.ogg';
                        fs.writeFileSync(path.join(output,filename),s);
                        rows.push({name,filename,source:e.name});
                    });
                }catch(err){missing.push({name,reason:String(err.message||err)});}
            }
        }finally{fs.closeSync(fd);}
    }
    rows.sort((a,b)=>a.name.localeCompare(b.name));
    const priority=['annc_M_ATL_StartMission_01','annc_M_STRT_BuildFort_01','annc_M_PowerStormShield_ReactDefCongrats_01','annc_M_DeliverGoods_DepositBluGlo'];
    const featured=rows.filter(x=>priority.includes(x.name));
    const render=x=>`<div class="clip"><b>${esc(x.name)}</b><audio controls preload="none" src="${encodeURIComponent(x.filename)}"></audio></div>`;
    fs.writeFileSync(path.join(output,'index.html'),`<!doctype html><meta charset="utf-8"><title>OT6.5 original announcer</title><style>body{font:16px system-ui;max-width:900px;margin:32px auto;padding:0 20px;background:#102123;color:#f4f4f4}h1{font-size:28px}.clip{display:grid;gap:8px;padding:12px 0;border-bottom:1px solid #536363;overflow-wrap:anywhere}audio{width:100%;max-width:440px}</style><h1>OT6.5 original announcer recordings</h1><p>${rows.length} exported streams, ${missing.length} skipped packages. Original local game assets, not synthesized audio.</p>${featured.length?'<h2>Start here</h2>'+featured.map(render).join(''):''}<h2>All recordings</h2>${rows.map(render).join('')}<p>See report.json for skipped packages.</p>`);
    fs.writeFileSync(path.join(output,'report.json'),JSON.stringify({exported:rows,skipped:missing},null,2));
    console.log(`Exported ${rows.length} Ogg recordings; skipped ${missing.length}.`);
    console.log(path.join(output,'index.html'));
    if(!rows.length)process.exitCode=2;
}
module.exports={vorbisStreams,run,create};
if(require.main===module)try{run(process.argv[2],process.argv[3]);}catch(e){console.error(e.message);process.exitCode=1;}
