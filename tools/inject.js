#!/usr/bin/env node
/*
 * inject.js - add the overlay dylib to the decrypted IPA and repack it.
 *
 *   node tools/inject.js <path-to-ipa> [<out-ipa>]
 *
 * Produces an unsigned IPA (plus the unpacked Payload directory next to it) that
 * still has to be signed with a developer/distribution profile on macOS.
 */
const fs = require('fs');
const path = require('path');
const { execFileSync } = require('child_process');

const DYLIB_NAME = 'KnivesOverlay.dylib';
const FRAMEWORK_NAME = 'KnivesOverlay.framework';
const FRAMEWORK_BIN = 'KnivesOverlay.dylib';
const LC_LOAD_DYLIB = 0xc;
const FRAMEWORK_INFO = `<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
  <key>CFBundleDevelopmentRegion</key><string>en</string>
  <key>CFBundleExecutable</key><string>${FRAMEWORK_BIN}</string>
  <key>CFBundleIdentifier</key><string>com.knivesoutez.koez.KnivesOverlay</string>
  <key>CFBundleInfoDictionaryVersion</key><string>6.0</string>
  <key>CFBundleName</key><string>KnivesOverlay</string>
  <key>CFBundlePackageType</key><string>FMWK</string>
  <key>CFBundleShortVersionString</key><string>1.0</string>
  <key>CFBundleVersion</key><string>1</string>
  <key>MinimumOSVersion</key><string>13.0</string>
</dict></plist>
`;

const root = path.resolve(__dirname, '..');
const dylib = path.join(root, 'build', DYLIB_NAME);

function fail(msg) {
    console.error('error: ' + msg);
    process.exit(1);
}

function memmove(buf, dst, src, len) {
    if (dst === src)
        return;
    const tmp = Buffer.from(buf.subarray(src, src + len));
    tmp.copy(buf, dst);
}

function align8(n) {
    return (n + 7) & ~7;
}

/* ---------- mach-o ---------- */
function patchBinary(file) {
    const buf = fs.readFileSync(file);
    if (buf.readUInt32LE(0) !== 0xfeedfacf)
        fail('not a thin arm64 Mach-O');
    if (buf.readUInt32LE(4) !== 0x0100000c)
        fail('unexpected cputype');

    const ncmds = buf.readUInt32LE(16);
    const sizeofcmds = buf.readUInt32LE(20);
    let off = 32;
    let firstSection = Infinity;
    const rpaths = [];

    for (let i = 0; i < ncmds; i++) {
        const cmd = buf.readUInt32LE(off);
        const size = buf.readUInt32LE(off + 4);
        const base = cmd & 0x7fffffff;
        if (base === 0x19) {
            const nsects = buf.readUInt32LE(off + 64);
            for (let s = 0; s < nsects; s++) {
                const so = off + 72 + s * 80;
                const fo = buf.readUInt32LE(so + 48);
                if (fo > 0 && fo < firstSection)
                    firstSection = fo;
            }
        } else if (base === 0x1c) {
            const no = buf.readUInt32LE(off + 8);
            rpaths.push(buf.toString('utf8', off + no, off + size).replace(/\0/g, ''));
        } else if (base === 0xc) {
            const no = buf.readUInt32LE(off + 8);
            const name = buf.toString('utf8', off + no, off + size).replace(/\0/g, '');
            if (name.includes('KnivesOverlay'))
                fail('binary already contains KnivesOverlay');
        }
        off += size;
    }

    if (!rpaths.some((r) => r.includes('Frameworks')))
        fail('no @executable_path/Frameworks rpath, cannot reference the dylib');

    const install = '@rpath/' + FRAMEWORK_NAME + '/' + FRAMEWORK_BIN;
    const nameBytes = Buffer.from(install + '\0', 'utf8');
    const cmdSize = align8(24 + nameBytes.length);
    const lc = Buffer.alloc(cmdSize);
    lc.writeUInt32LE(LC_LOAD_DYLIB, 0);
    lc.writeUInt32LE(cmdSize, 4);
    lc.writeUInt32LE(24, 8); // name offset
    lc.writeUInt32LE(2, 12); // timestamp
    lc.writeUInt32LE(0x10000, 16); // current version
    lc.writeUInt32LE(0x10000, 20); // compat version
    nameBytes.copy(lc, 24);

    /* 先頭に置く: 依存 dylib はこれが最初になり、アンチチートフレームワークの
       コンストラクタより先にフックを仕込める。既存のロードコマンド列は
       cmdSize だけ後ろ（ゼロパディング側）へずらす。セクションの fileoff は
       変化しないのでコード内の PC 相対参照は無傷。 */
    /* 末尾に追加する。先頭に挿すと two-level namespace のライブラリ序数が 1 つ
       ずれて、AVFoundation のシンボルが ARKit から解決される等の誤解決になる。
       末尾なら既存の序数は不変で、セクションの fileoff も動かない。 */
    const insertAt = 32 + sizeofcmds;
    if (insertAt + cmdSize > firstSection)
        fail('not enough header slack for a new load command');

    const out = Buffer.from(buf);
    lc.copy(out, insertAt);
    out.writeUInt32LE(ncmds + 1, 16);
    out.writeUInt32LE(sizeofcmds + cmdSize, 20);
    fs.writeFileSync(file, out);
    console.log(`patched ${path.basename(file)} (+${cmdSize} bytes, ${install})`);
}

/*
 * 復号済みバイナリは LC_ENCRYPTION_INFO が cryptid 0 のため、App Store Connect が
 * 90125（暗号化情報が無効 / Apple のリンカー製に見えない）で拒否する。
 * __TEXT の __text 範囲を暗号領域として cryptid 1 を書き込む（提出時は暗号化済み扱いでよい）。
 */
function markEncrypted(file) {
    const buf = fs.readFileSync(file);
    if (buf.readUInt32LE(0) !== 0xfeedfacf) return;
    const ncmds = buf.readUInt32LE(16);
    let off = 32;
    let enc = -1;
    let segOff = 0;
    let segSize = 0;
    let segCmd = -1;
    let bv = -1;
    for (let i = 0; i < ncmds; i++) {
        const cmd = buf.readUInt32LE(off);
        const base = cmd & 0x7fffffff;
        const size = buf.readUInt32LE(off + 4);
        if (base === 0x2c || base === 0x21) enc = off;
        if (base === 0x32) bv = off;
        if (base === 0x19 && buf.toString('ascii', off + 8, off + 24).replace(/\0/g, '') === '__TEXT') {
            segOff = buf.readUInt32LE(off + 40);
            segSize = Number(buf.readBigUInt64LE(off + 32)); /* vmsize */
            segCmd = off;
        }
        off += size;
    }
    if (enc < 0) {
        console.log('!! LC_ENCRYPTION_INFO not found, App Store Connect will reject');
        return;
    }
    // KO_ZERO=1 なら「未暗号化」として範囲を全消しにする
    const zero = process.env.KO_ZERO === '1';
    const cryptOff = zero ? 0 : (segOff > 0 ? segOff : 0x4000);
    const cryptSize = zero ? 0 : (segSize > cryptOff ? segSize - cryptOff : 0x1000);
    buf.writeUInt32LE(cryptOff, enc + 8);
    buf.writeUInt32LE(cryptSize, enc + 12);
    if (segCmd >= 0 && !zero)
        buf.writeUInt32LE(7, segCmd + 56); /* FairPlay 済みと同じ __TEXT の maxprot=rwx */
    buf.writeUInt32LE(process.env.KO_CRYPTID === '1' ? 1 : 0, enc + 16);
    if (bv >= 0 && process.env.KO_SDK) {
        const v = process.env.KO_SDK.split('.').map(Number);
        buf.writeUInt32LE(((v[0] & 0xffff) << 16) | (v[1] & 0xff), bv + 16);
    }
    fs.writeFileSync(file, buf);
    console.log(`normalised encryption info on ${require('path').basename(file)}: cryptoff=0x${cryptOff.toString(16)} cryptsize=0x${cryptSize.toString(16)} cryptid=${buf.readUInt32LE(enc + 16)}`);
}
/*
 * App Store Connect はアプリ本体に LC_ENCRYPTION_INFO(cryptid 0) を要求するが、
 * dylib に付いていると「Apple のリンカーで作られていない」として 90125 で弾かれる。
 * 埋め込む dylib からは LC_ENCRYPTION_INFO_64 を取り除く。
 */
function stripEncryption(file) {
    const buf = fs.readFileSync(file);
    if (buf.readUInt32LE(0) !== 0xfeedfacf) return;
    const ncmds = buf.readUInt32LE(16);
    const sizeofcmds = buf.readUInt32LE(20);
    let off = 32;
    let hit = -1;
    let hitSize = 0;
    for (let i = 0; i < ncmds; i++) {
        const cmd = buf.readUInt32LE(off) & 0x7fffffff;
        const size = buf.readUInt32LE(off + 4);
        if (cmd === 0x2c || cmd === 0x21) {
            hit = off;
            hitSize = size;
            break;
        }
        off += size;
    }
    if (hit < 0) return;
    buf.copy(buf, hit, hit + hitSize, 32 + sizeofcmds);
    buf.fill(0, 32 + sizeofcmds - hitSize, 32 + sizeofcmds);
    buf.writeUInt32LE(ncmds - 1, 16);
    buf.writeUInt32LE(sizeofcmds - hitSize, 20);
    fs.writeFileSync(file, buf);
    console.log(`stripped LC_ENCRYPTION_INFO (${hitSize} bytes) from ${path.basename(file)}`);
}

/* ---------- zip writer (store only, keeps unix modes) ---------- */
const CRC_TABLE = (() => {
    const t = new Int32Array(256);
    for (let n = 0; n < 256; n++) {
        let c = n;
        for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1;
        t[n] = c;
    }
    return t;
})();

function crc32(buf) {
    let c = -1;
    for (let i = 0; i < buf.length; i++) c = CRC_TABLE[(c ^ buf[i]) & 0xff] ^ (c >>> 8);
    return (c ^ -1) >>> 0;
}

function writeAll(fd, buf) {
    let done = 0;
    while (done < buf.length) {
        const n = fs.writeSync(fd, buf, done, buf.length - done);
        if (n <= 0) throw new Error('short write');
        done += n;
    }
}

function dosTime(d) {
    const time = (d.getHours() << 11) | (d.getMinutes() << 5) | (d.getSeconds() >> 1);
    const date = ((d.getFullYear() - 1980) << 9) | ((d.getMonth() + 1) << 5) | d.getDate();
    return { time, date };
}

function writeZip(srcDir, outFile) {
    const fd = fs.openSync(outFile, 'w');
    const entries = [];
    const stamp = dosTime(new Date());
    let offset = 0;

    const walk = (abs, rel) => {
        const st = fs.statSync(abs);
        const isDir = st.isDirectory();
        const name = (isDir ? rel + '/' : rel).replace(/\\/g, '/');
        const data = isDir ? Buffer.alloc(0) : fs.readFileSync(abs);
        const crc = isDir ? 0 : crc32(data);
        const mode = isDir ? 0o40755 : ((st.mode & 0o777) | (data[0] === 0x7f || /\.dylib$/.test(name) ? 0o111 : 0) | 0o100000);
        const local = Buffer.alloc(30);
        local.writeUInt32LE(0x04034b50, 0);
        local.writeUInt16LE(20, 4);
        local.writeUInt16LE(0, 6);
        local.writeUInt16LE(0, 8);
        local.writeUInt16LE(stamp.time, 10);
        local.writeUInt16LE(stamp.date, 12);
        local.writeUInt32LE(crc, 14);
        local.writeUInt32LE(data.length, 18);
        local.writeUInt32LE(data.length, 22);
        const nb = Buffer.from(name, 'utf8');
        local.writeUInt16LE(nb.length, 26);
        local.writeUInt16LE(0, 28);
        writeAll(fd, local);
        writeAll(fd, nb);
        if (data.length) {
            writeAll(fd, data);
        }
        entries.push({ name, crc, size: data.length, offset, mode });
        offset += local.length + nb.length + data.length;
        if (isDir) {
            for (const child of fs.readdirSync(abs).sort())
                walk(path.join(abs, child), rel ? rel + '/' + child : child);
        }
    };
    walk(srcDir, path.basename(srcDir));

    const cdStart = offset;
    for (const e of entries) {
        const nb = Buffer.from(e.name, 'utf8');
        const cd = Buffer.alloc(46);
        cd.writeUInt32LE(0x02014b50, 0);
        cd.writeUInt16LE(0x031e, 4); // made by unix
        cd.writeUInt16LE(20, 6);
        cd.writeUInt16LE(0, 8);
        cd.writeUInt16LE(0, 10);
        cd.writeUInt16LE(stamp.time, 12);
        cd.writeUInt16LE(stamp.date, 14);
        cd.writeUInt32LE(e.crc, 16);
        cd.writeUInt32LE(e.size, 20);
        cd.writeUInt32LE(e.size, 24);
        cd.writeUInt16LE(nb.length, 28);
        cd.writeUInt16LE(0, 30);
        cd.writeUInt16LE(0, 32);
        cd.writeUInt16LE(0, 34);
        cd.writeUInt16LE(0, 36);
        cd.writeUInt32LE(((e.mode & 0xffff) << 16) >>> 0, 38);
        cd.writeUInt32LE(e.offset, 42);
        writeAll(fd, cd);
        writeAll(fd, nb);
        offset += cd.length + nb.length;
    }
    const cdSize = offset - cdStart;
    const end = Buffer.alloc(22);
    end.writeUInt32LE(0x06054b50, 0);
    end.writeUInt16LE(entries.length, 8);
    end.writeUInt16LE(entries.length, 10);
    end.writeUInt32LE(cdSize, 12);
    end.writeUInt32LE(cdStart, 16);
    writeAll(fd, end);
    fs.closeSync(fd);
}

/* ---------- main ---------- */
function main() {
    const ipa = process.argv[2];
    if (!ipa) fail('usage: node tools/inject.js <ipa> [out-ipa]');
    if (!fs.existsSync(dylib)) fail('build the dylib first (node tools/build.js)');

    const outIpa = process.argv[3] || path.join(root, 'build', 'KnivesOut_cheat_unsigned.ipa');
    const work = path.join(root, 'build', 'payload');
    fs.rmSync(work, { recursive: true, force: true });
    fs.mkdirSync(work, { recursive: true });

    console.log('unpacking ipa ...');
    execFileSync('tar', ['-xf', path.resolve(ipa), '-C', work], { stdio: 'inherit' });

    const app = path.join(work, 'Payload', 'Game.app');
    if (!fs.existsSync(path.join(app, 'Game')))
        fail('Game.app/Game not found in the ipa');

    patchBinary(path.join(app, 'Game'));

    const fw = path.join(app, 'Frameworks');
    fs.mkdirSync(fw, { recursive: true });
    const fwDir = path.join(fw, FRAMEWORK_NAME);
    fs.mkdirSync(fwDir, { recursive: true });
    fs.copyFileSync(dylib, path.join(fwDir, FRAMEWORK_BIN));
    fs.writeFileSync(path.join(fwDir, 'Info.plist'), FRAMEWORK_INFO);

    /* 改変前の Info.plist を同梱し、実行時に元の内容として見せる */
    fs.copyFileSync(path.join(app, 'Info.plist'), path.join(fwDir, 'info.orig'));

    /* mtime を揃える */
    const stamp = new Date(process.env.KO_MTIME || '2026-11-12T07:07:00Z');
    for (const f of ['Game', 'Info.plist']) {
        try { fs.utimesSync(path.join(app, f), stamp, stamp); } catch (e) {}
    }
    if (process.env.KO_MARK_ENCRYPTED === '1') {
        markEncrypted(path.join(app, 'Game'));
        markEncrypted(path.join(fwDir, FRAMEWORK_BIN));
    }
    console.log('copied ' + FRAMEWORK_NAME + '/' + FRAMEWORK_BIN + ' into Frameworks/');

    fs.rmSync(path.join(app, '_CodeSignature'), { recursive: true, force: true });
    fs.rmSync(path.join(work, 'META-INF'), { recursive: true, force: true });

    console.log('packing ' + path.basename(outIpa) + ' ...');
    writeZip(path.join(work, 'Payload'), outIpa);
    const mb = (fs.statSync(outIpa).size / 1048576).toFixed(1);
    console.log(`ok -> ${outIpa} (${mb} MB)`);
    console.log('unsigned payload kept at ' + path.join(work, 'Payload'));
}

main();
