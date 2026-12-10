// ws9p.js: a browser's 9P2000 client for aux/ws9p (README.md, "9P for
// browser clients"): the account's files over this origin's /9p/fs
// WebSocket, one WebSocket message one 9P message.  The first message is
// the session (`session TOKEN`); the server checks it, then serves the
// account's exportfs.  A close frame's code says what to do: 4001 sign in
// again, 4029 and 1011 retry later, 1000 reconnect when needed.
//
//   import { Ws9p, OREAD } from './ws9p.js';
//   const fs = new Ws9p({ url: 'wss://host/9p/fs', session: token, onclose(code, reason) {} });
//   await fs.connect();
//   const text = await fs.readText('/usr/glenda/lib/profile');
//
// Paths are absolute in the export (/usr/NAME/...).  The calls follow
// plan2001-wasm32's jsfs.js, so a page can move from a WASM32 machine to
// this client without changing its file code:
//   stat(path), fstat(fid)	-> Dir { name, qid: { path, vers, type }, mode, length, mtime, atime, uid, gid, muid }
//   open(path, mode), create(path, mode, perm)	-> { fid, iounit }
//   read(fid, offset, count) -> Uint8Array;  wait(...) the same (a blocking read)
//   write(fid, offset, bytes) -> n;  close(fid);  remove(path)
//   wstat(path, { name, mode, gid, length, mtime }), fwstat(fid, ...)
//   readdir(path) -> [Dir];  readFile(path, { max });  readText(path)
//   writeFile(path, bytes, { perm, excl, publish: { name, gid, mode } })
// An error rejects with Error(the server's error string).  A lost
// connection rejects every pending call with Error('hungup: ...'), its
// .code the close code; fids do not survive it: connect() again and redo
// the operation.
//
// No dependencies; plain ES module for browsers (and Node with an
// injected WebSocket, for tests).
'use strict';

export const PROTO = '9p.plan2001.1';
export const OREAD = 0, OWRITE = 1, ORDWR = 2, OEXEC = 3, OTRUNC = 16, ORCLOSE = 64, OEXCL = 0x1000;
export const DMDIR = 0x80000000, DMAPPEND = 0x40000000, DMEXCL = 0x20000000;
export const MREPL = 0, MBEFORE = 1, MAFTER = 2, MCREATE = 4;	/* jsfs.js's, for callers' constants */
export const IOHDRSZ = 24;
export const MSIZE = IOHDRSZ + 32768;	/* aux/ws9p's largest */

const T = {
	version: 100, auth: 102, attach: 104, error: 107, flush: 108, walk: 110, open: 112,
	create: 114, read: 116, write: 118, clunk: 120, remove: 122, stat: 124, wstat: 126,
};
const NOTAG = 0xffff, NOFID = 0xffffffff, MAXWELEM = 16;
const enc = new TextEncoder(), dec = new TextDecoder();

// --- 9P messages ---

class Out {
	constructor() { this.parts = []; this.n = 0; }
	u8(v) { this.parts.push(Uint8Array.of(v & 0xff)); this.n += 1; return this; }
	u16(v) { const b = new Uint8Array(2); new DataView(b.buffer).setUint16(0, v, true); this.parts.push(b); this.n += 2; return this; }
	u32(v) { const b = new Uint8Array(4); new DataView(b.buffer).setUint32(0, v >>> 0, true); this.parts.push(b); this.n += 4; return this; }
	u64(v) { const b = new Uint8Array(8); new DataView(b.buffer).setBigUint64(0, BigInt(v), true); this.parts.push(b); this.n += 8; return this; }
	str(s) { const b = enc.encode(s); this.u16(b.length); this.bytes(b); return this; }
	bytes(b) { this.parts.push(b); this.n += b.length; return this; }
	msg(type, tag) {
		const m = new Uint8Array(7 + this.n), v = new DataView(m.buffer);
		v.setUint32(0, m.length, true);
		m[4] = type;
		v.setUint16(5, tag, true);
		let at = 7;
		for (const p of this.parts) { m.set(p, at); at += p.length; }
		return m;
	}
}

class In {
	constructor(b) { this.b = b; this.v = new DataView(b.buffer, b.byteOffset, b.byteLength); this.at = 0; }
	u8() { return this.b[this.at++]; }
	u16() { const x = this.v.getUint16(this.at, true); this.at += 2; return x; }
	u32() { const x = this.v.getUint32(this.at, true); this.at += 4; return x; }
	u64() { const x = this.v.getBigUint64(this.at, true); this.at += 8; return x; }
	str() { const n = this.u16(); const s = dec.decode(this.b.subarray(this.at, this.at + n)); this.at += n; return s; }
	bytes(n) { const s = this.b.subarray(this.at, this.at + n); this.at += n; return s; }
	qid() { const type = this.u8(), vers = this.u32(), path = this.u64(); return { path: String(path), vers, type }; }
}

// a stat entry (stat(5)); Number for times and lengths below 2^53
function dir(r) {
	r.u16();	/* size */
	r.u16(); r.u32();	/* type, dev */
	const qid = r.qid(), mode = r.u32() >>> 0, atime = r.u32(), mtime = r.u32();
	const length = Number(r.u64());
	return { name: r.str(), qid, mode, length, mtime, atime, uid: r.str(), gid: r.str(), muid: r.str() };
}

// a wstat's entry: ~0 and '' leave a field as it is (stat(5))
function wdir(d) {
	const num = (v) => (v === undefined ? null : Number(v));
	const mode = num(d.mode), mtime = num(d.mtime), length = num(d.length);
	const body = new Out()
		.u16(0xffff).u32(0xffffffff)	/* type, dev */
		.u8(0xff).u32(0xffffffff).u64(0xffffffffffffffffn)	/* qid */
		.u32(mode === null ? 0xffffffff : mode)
		.u32(0xffffffff)	/* atime */
		.u32(mtime === null ? 0xffffffff : mtime)
		.u64(length === null ? 0xffffffffffffffffn : length)
		.str(d.name ?? '').str('').str(d.gid ?? '').str('');
	const all = new Out().u16(body.n);
	for (const p of body.parts) all.bytes(p);
	return all;
}

function walknames(path) {
	return String(path).split('/').filter((x) => x !== '' && x !== '.');
}

function hungup(why, code) {
	return Object.assign(new Error('hungup: ' + why), { code });
}

export class Ws9p {
	constructor({ url, session, WebSocket = globalThis.WebSocket, msize = MSIZE, aname = '', onclose = null }) {
		this.url = url;
		this.session = session;
		this.WS = WebSocket;
		this.want = Math.min(msize, MSIZE);
		this.aname = aname;
		this.onclose = onclose;
		this.ws = null;
		this.msize = 0;
		this.pending = new Map();	/* tag -> { resolve, reject } */
		this.nexttag = 0;
		this.fids = new Set();
		this.nextfid = 1;	/* 0 is the root */
		this.open_ = false;
	}

	get connected() { return this.open_; }

	// the connection, the session, Tversion and Tattach (the root, fid 0)
	connect() {
		if (this.connecting) return this.connecting;
		this.connecting = (async () => {
			const ws = new this.WS(this.url, PROTO);
			ws.binaryType = 'arraybuffer';
			this.ws = ws;
			await new Promise((resolve, reject) => {
				ws.onopen = resolve;
				ws.onerror = () => reject(hungup('could not connect', 1006));
				ws.onclose = (e) => reject(hungup(e.reason || 'closed', e.code));
			});
			this.open_ = true;
			ws.onmessage = (e) => this.receive(e.data);
			ws.onerror = () => {};
			ws.onclose = (e) => this.closed(e.code, e.reason);
			ws.send('session ' + this.session);
			const r = await this.rpc(T.version, new Out().u32(this.want).str('9P2000'), NOTAG);
			this.msize = Math.min(r.u32(), this.want);
			if (r.str() !== '9P2000') throw new Error('9P: version not 9P2000');
			await this.rpc(T.attach, new Out().u32(0).u32(NOFID).str('').str(this.aname));
		})();
		return this.connecting.finally(() => { this.connecting = null; });
	}

	// the connection's end: every fid with it
	disconnect() {
		if (this.ws) this.ws.close(1000);
		this.closed(1000, 'closed by the client');
	}

	closed(code, reason) {
		if (!this.open_ && !this.pending.size) return;
		this.open_ = false;
		const e = hungup(reason || 'the connection ended', code);
		for (const p of this.pending.values()) p.reject(e);
		this.pending.clear();
		this.fids.clear();
		this.onclose?.(code, reason);
	}

	receive(data) {
		if (typeof data === 'string') return;	/* the protocol has none after the session */
		const b = new Uint8Array(data);
		const r = new In(b);
		const size = r.u32(), type = r.u8(), tag = r.u16();
		if (size !== b.length) return;
		const p = this.pending.get(tag);
		if (!p) return;
		this.pending.delete(tag);
		if (type === T.error) p.reject(new Error(r.str()));
		else if (type !== p.type + 1) p.reject(new Error('9P: reply ' + type + ' to ' + p.type));
		else p.resolve(r);
	}

	tag() {
		for (let i = 0; i < NOTAG; i++) {
			const t = this.nexttag;
			this.nexttag = (this.nexttag + 1) % NOTAG;
			if (!this.pending.has(t)) return t;
		}
		throw new Error('9P: no free tag');
	}

	rpc(type, body, tag = this.tag()) {
		if (!this.open_) return Promise.reject(hungup('not connected', 1006));
		const m = body.msg(type, tag);
		return new Promise((resolve, reject) => {
			this.pending.set(tag, { resolve, reject, type });
			try { this.ws.send(m); }
			catch (e) { this.pending.delete(tag); reject(hungup(e.message, 1006)); }
		});
	}

	newfid() {
		while (this.fids.has(this.nextfid) || this.nextfid === 0 || this.nextfid === NOFID)
			this.nextfid = (this.nextfid + 1) >>> 0;
		const f = this.nextfid;
		this.nextfid = (this.nextfid + 1) >>> 0;
		this.fids.add(f);
		return f;
	}

	async clunk(fid) {
		try { await this.rpc(T.clunk, new Out().u32(fid)); }
		finally { this.fids.delete(fid); }
	}

	// a new fid for path: Twalk from the root, MAXWELEM names at a time
	async walk(path) {
		const names = walknames(path), fid = this.newfid();
		let from = 0, done = 0;
		try {
			do {
				const part = names.slice(done, done + MAXWELEM);
				const o = new Out().u32(from).u32(fid).u16(part.length);
				for (const n of part) o.str(n);
				const r = await this.rpc(T.walk, o);
				/* a walk short of its names leaves newfid as it was (walk(5)) */
				if (r.u16() !== part.length) throw new Error(`'${path}' file does not exist`);
				from = fid;
				done += part.length;
			} while (done < names.length);
			return fid;
		} catch (e) {
			if (from === fid) await this.clunk(fid).catch(() => {});
			else this.fids.delete(fid);
			throw e;
		}
	}

	async stat(path) {
		const fid = await this.walk(path);
		try { return await this.fstat(fid); }
		finally { this.clunk(fid).catch(() => {}); }
	}

	async fstat(fid) {
		const r = await this.rpc(T.stat, new Out().u32(Number(fid)));
		r.u16();	/* nstat */
		return dir(r);
	}

	async open(path, mode = OREAD) {
		const fid = await this.walk(path);
		try {
			const r = await this.rpc(T.open, new Out().u32(fid).u8(mode & 0xff));
			r.qid();
			return { fid, iounit: r.u32() || this.msize - IOHDRSZ };
		} catch (e) {
			this.clunk(fid).catch(() => {});
			throw e;
		}
	}

	// Plan 9's create(2): a name that exists is truncated unless OEXCL
	async create(path, mode, perm) {
		const names = walknames(path), name = names.pop();
		if (!name) throw new Error(`'${path}' bad create`);
		const fid = await this.walk(names.join('/'));
		try {
			const r = await this.rpc(T.create, new Out().u32(fid).str(name).u32(perm >>> 0).u8(mode & 0xff));
			r.qid();
			return { fid, iounit: r.u32() || this.msize - IOHDRSZ };
		} catch (e) {
			this.clunk(fid).catch(() => {});
			if ((mode & OEXCL) || !/exist/i.test(e.message)) throw e;
			return this.open(path, (mode & 0xff) | OTRUNC);
		}
	}

	async read(fid, offset, count) {
		count = Math.min(count, this.msize - IOHDRSZ);
		const r = await this.rpc(T.read, new Out().u32(Number(fid)).u64(offset).u32(count));
		return r.bytes(r.u32()).slice();
	}

	// a read that blocks until the file has something (/n/events): the same Tread
	wait(fid, offset, count) { return this.read(fid, offset, count); }

	async write(fid, offset, bytes) {
		const max = this.msize - IOHDRSZ;
		let done = 0;
		do {
			const part = bytes.subarray(done, Math.min(bytes.length, done + max));
			const r = await this.rpc(T.write, new Out().u32(Number(fid)).u64(Number(offset) + done).u32(part.length).bytes(part));
			const n = r.u32();
			done += n;
			if (n < part.length) break;
		} while (done < bytes.length);
		return done;
	}

	close(fid) { return this.clunk(Number(fid)); }

	async remove(path) {
		const fid = await this.walk(path);
		try { await this.rpc(T.remove, new Out().u32(fid)); }
		finally { this.fids.delete(fid); }	/* Tremove clunks even when it fails */
	}

	async wstat(path, d) {
		const fid = await this.walk(path);
		try { await this.fwstat(fid, d); }
		finally { this.clunk(fid).catch(() => {}); }
	}

	async fwstat(fid, d) {
		const s = wdir(d), o = new Out().u32(Number(fid)).u16(s.n);	/* nstat, then the entry */
		for (const p of s.parts) o.bytes(p);
		await this.rpc(T.wstat, o);
	}

	async readdir(path) {
		const { fid } = await this.open(path, OREAD);
		try {
			const all = [];
			let offset = 0;
			for (;;) {
				const b = await this.read(fid, offset, this.msize - IOHDRSZ);
				if (!b.length) return all;
				offset += b.length;
				const r = new In(b);
				while (r.at < b.length) all.push(dir(r));
			}
		} finally {
			this.clunk(fid).catch(() => {});
		}
	}

	async readFile(path, { max = 16 * 1024 * 1024 } = {}) {
		const { fid } = await this.open(path, OREAD);
		try {
			const length = (await this.fstat(fid)).length;
			if (length > max) throw new Error(path + ': too large');
			const parts = [];
			let off = 0;
			for (;;) {
				const b = await this.read(fid, off, this.msize - IOHDRSZ);
				if (!b.length) break;
				off += b.length;
				if (off > max) throw new Error(path + ': too large');
				parts.push(b);
			}
			const out = new Uint8Array(off);
			let at = 0;
			for (const p of parts) { out.set(p, at); at += p.length; }
			return out;
		} finally {
			this.clunk(fid).catch(() => {});
		}
	}

	async readText(path, opt) { return dec.decode(await this.readFile(path, opt)); }

	/*
	 * As jsfs.js's: written under path, then published with one fwstat
	 * (a new name, group and mode at once: a reader sees nothing or the
	 * whole file).  On failure the partial file is removed only when this
	 * call made it (excl) or it is a staging name (publish).
	 */
	async writeFile(path, bytes, { perm = 0o644, excl = false, publish = null } = {}) {
		if (typeof bytes === 'string') bytes = enc.encode(bytes);
		const { fid } = await this.create(path, OWRITE | (excl ? OEXCL : 0), perm);
		try {
			if (await this.write(fid, 0, bytes) !== bytes.length) throw new Error(path + ': short write');
			if (publish) await this.fwstat(fid, publish);
		} catch (e) {
			await this.clunk(fid).catch(() => {});
			if (excl || publish) await this.remove(path).catch(() => {});
			throw e;
		}
		await this.clunk(fid);
	}
}
