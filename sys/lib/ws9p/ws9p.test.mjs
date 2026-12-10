// ws9p.js against an in-memory 9P2000 server behind a fake WebSocket:
// node --test sys/lib/ws9p/
import test from 'node:test';
import assert from 'node:assert/strict';
import { Ws9p, OREAD, OWRITE, ORDWR, OEXCL, DMDIR, PROTO, IOHDRSZ } from './ws9p.js';

const enc = new TextEncoder(), dec = new TextDecoder();

// --- a small 9P2000 server: one tree, fids per connection ---

function node(name, mode, data = new Uint8Array(0)) {
	return { name, mode, data, kids: mode & DMDIR ? new Map() : null, path: BigInt(++node.n), vers: 0, mtime: 1, gid: 'sys' };
}
node.n = 0;

function tree() {
	const root = node('/', DMDIR | 0o775);
	const add = (dir, n) => { dir.kids.set(n.name, n); n.parent = dir; return n; };
	const usr = add(root, node('usr', DMDIR | 0o775));
	const g = add(usr, node('glenda', DMDIR | 0o775));
	add(g, node('profile', 0o644, enc.encode('bind -a $home/bin/rc /bin\n')));
	let deep = g;
	for (let i = 0; i < 20; i++) deep = add(deep, node('d' + i, DMDIR | 0o775));
	add(deep, node('leaf', 0o644, enc.encode('deep')));
	add(root, node('events', 0o666));
	return { root, add };
}

function rd(b) {
	const v = new DataView(b.buffer, b.byteOffset, b.byteLength);
	let at = 0;
	return {
		u8: () => b[at++], u16: () => { const x = v.getUint16(at, true); at += 2; return x; },
		u32: () => { const x = v.getUint32(at, true); at += 4; return x; },
		u64: () => { const x = v.getBigUint64(at, true); at += 8; return x; },
		str() { const n = this.u16(); const s = dec.decode(b.subarray(at, at + n)); at += n; return s; },
		bytes(n) { const s = b.subarray(at, at + n); at += n; return s; },
	};
}

function wr() {
	const a = [];
	const w = {
		u8(x) { a.push(Uint8Array.of(x)); return w; },
		u16(x) { const b = new Uint8Array(2); new DataView(b.buffer).setUint16(0, x, true); a.push(b); return w; },
		u32(x) { const b = new Uint8Array(4); new DataView(b.buffer).setUint32(0, x >>> 0, true); a.push(b); return w; },
		u64(x) { const b = new Uint8Array(8); new DataView(b.buffer).setBigUint64(0, BigInt(x), true); a.push(b); return w; },
		str(s) { const b = enc.encode(s); w.u16(b.length); a.push(b); return w; },
		bytes(b) { a.push(b); return w; },
		qid(n) { return w.u8(n.mode & DMDIR ? 0x80 : 0).u32(n.vers).u64(n.path); },
		done() { const n = a.reduce((s, x) => s + x.length, 0), m = new Uint8Array(n); let o = 0; for (const x of a) { m.set(x, o); o += x.length; } return m; },
	};
	return w;
}

function statbytes(n) {
	const body = wr().u16(0).u32(0).qid(n).u32(n.mode).u32(n.mtime).u32(n.mtime).u64(n.kids ? 0 : n.data.length)
		.str(n.name).str('glenda').str(n.gid).str('glenda').done();
	return wr().u16(body.length).bytes(body).done();
}

class Server {
	constructor({ msize = 8192 + IOHDRSZ } = {}) {
		this.t = tree();
		this.msize = msize;
		this.seen = [];	/* T-message types in order */
		this.blocked = [];	/* reads of /events waiting for post() */
	}

	// one connection: returns a fake WebSocket class bound to this server
	socket(opts = {}) {
		const srv = this;
		return class FakeWS {
			constructor(url, proto) {
				assert.equal(proto, PROTO);
				this.url = url;
				this.fids = new Map();
				this.session = null;
				srv.last = this;
				queueMicrotask(() => (opts.refuse ? this.end(4001, 'session') : this.onopen?.()));
			}
			send(m) {
				if (this.dead) throw new Error('closed');
				if (typeof m === 'string') { this.session = m; if (m !== 'session good') queueMicrotask(() => this.end(4001, 'session ended')); return; }
				assert.ok(m instanceof Uint8Array);
				const r = srv.handle(this, m);
				if (r) queueMicrotask(() => !this.dead && this.onmessage?.({ data: r.buffer.slice(r.byteOffset, r.byteOffset + r.byteLength) }));
			}
			close(code) { this.end(code ?? 1005, ''); }
			end(code, reason) { if (this.dead) return; this.dead = true; queueMicrotask(() => this.onclose?.({ code, reason })); }
		};
	}

	post(text) {
		for (const w of this.blocked.splice(0)) w(enc.encode(text));
	}

	handle(c, m) {
		const r = rd(m), size = r.u32(), type = r.u8(), tag = r.u16();
		if (c.session !== 'session good') return null;	/* aux/ws9p serves nothing before the session */
		assert.equal(size, m.length);
		assert.ok(size <= this.msize, 'message larger than msize');
		this.seen.push(type);
		const reply = (t, f) => { const b = f ? f(wr()).done() : new Uint8Array(0); return wr().u32(7 + b.length).u8(t).u16(tag).bytes(b).done(); };
		const err = (s) => reply(107, (w) => w.str(s));
		const fid = (f) => c.fids.get(f);
		switch (type) {
		case 100: { const ms = r.u32(); this.msize = Math.min(ms, this.msize); return reply(101, (w) => w.u32(this.msize).str(r.str())); }
		case 104: { const f = r.u32(); r.u32(); r.str(); r.str(); c.fids.set(f, { n: this.t.root }); return reply(105, (w) => w.qid(this.t.root)); }
		case 110: {
			const f = r.u32(), nf = r.u32(), k = r.u16();
			assert.ok(k <= 16, 'more than MAXWELEM names');
			let n = fid(f)?.n;
			if (!n) return err('unknown fid');
			if (nf !== f && c.fids.has(nf)) return err('fid in use');
			const qs = [];
			for (let i = 0; i < k; i++) {
				const name = r.str();
				const x = name === '..' ? n.parent ?? n : n.kids?.get(name);
				if (!x) break;
				n = x;
				qs.push(n);
			}
			if (k && !qs.length) return err(`'${'x'}' file does not exist`);
			if (qs.length === k) c.fids.set(nf, { n });
			return reply(111, (w) => { w.u16(qs.length); for (const q of qs) w.qid(q); return w; });
		}
		case 112: { const f = fid(r.u32()); const mode = r.u8(); if (!f) return err('unknown fid'); f.open = mode; if (mode & 16) { f.n.data = new Uint8Array(0); f.n.vers++; } return reply(113, (w) => w.qid(f.n).u32(0)); }
		case 114: {
			const f = fid(r.u32()), name = r.str(), perm = r.u32(), mode = r.u8();
			if (!f?.n.kids) return err('not a directory');
			if (f.n.kids.has(name)) return err(`'${name}' file already exists`);
			f.n = this.t.add(f.n, node(name, perm));
			f.open = mode;
			return reply(115, (w) => w.qid(f.n).u32(0));
		}
		case 116: {
			const f = fid(r.u32()), off = Number(r.u64()), count = r.u32();
			if (f?.open === undefined) return err('not open');
			if (f.n.name === 'events') {
				this.blocked.push((b) => { if (!c.dead) c.onmessage?.({ data: reply(117, (w) => w.u32(b.length).bytes(b)).buffer }); });
				return null;
			}
			let b;
			if (f.n.kids) {
				const all = [...f.n.kids.values()].map(statbytes);
				const out = [];
				let skip = off, n = 0;
				for (const s of all) { if (skip > 0) { skip -= s.length; continue; } if (n + s.length > count) break; out.push(s); n += s.length; }
				b = wr(); for (const s of out) b.bytes(s); b = b.done();
			} else b = f.n.data.subarray(off, off + count);
			return reply(117, (w) => w.u32(b.length).bytes(b));
		}
		case 118: {
			const f = fid(r.u32()), off = Number(r.u64()), n = r.u32(), b = r.bytes(n);
			if (f?.open === undefined) return err('not open');
			if (f.n.name === 'events') { this.post(dec.decode(b)); return reply(119, (w) => w.u32(n)); }
			const d = new Uint8Array(Math.max(f.n.data.length, off + n));
			d.set(f.n.data); d.set(b, off); f.n.data = d; f.n.vers++;
			return reply(119, (w) => w.u32(n));
		}
		case 120: { const f = r.u32(); if (!c.fids.delete(f)) return err('unknown fid'); return reply(121); }
		case 122: { const k = r.u32(), f = fid(k); c.fids.delete(k); if (!f) return err('unknown fid'); if (f.n.kids?.size) return err('directory not empty'); f.n.parent.kids.delete(f.n.name); return reply(123); }
		case 124: { const f = fid(r.u32()); if (!f) return err('unknown fid'); const s = statbytes(f.n); return reply(125, (w) => w.u16(s.length).bytes(s)); }
		case 126: {
			const f = fid(r.u32()); r.u16(); r.u16(); r.u16(); r.u32(); r.u8(); r.u32(); r.u64();
			const mode = r.u32(); r.u32(); const mtime = r.u32(); const len = r.u64(); const name = r.str(); r.str(); const gid = r.str();
			if (!f) return err('unknown fid');
			if (name) { if (f.n.parent.kids.has(name)) return err('file already exists'); f.n.parent.kids.delete(f.n.name); f.n.name = name; f.n.parent.kids.set(name, f.n); }
			if (mode !== 0xffffffff) f.n.mode = mode;
			if (mtime !== 0xffffffff) f.n.mtime = mtime;
			if (len !== 0xffffffffffffffffn) f.n.data = f.n.data.subarray(0, Number(len));
			if (gid) f.n.gid = gid;
			return reply(127);
		}
		default: return err('unsupported ' + type);
		}
	}
}

async function client(srv, opts = {}) {
	const closes = [];
	const fs = new Ws9p({ url: 'wss://example/9p/fs', session: opts.session ?? 'good', WebSocket: srv.socket(opts), onclose: (c, why) => closes.push(c), ...(opts.msize ? { msize: opts.msize } : {}) });
	await fs.connect();
	return { fs, closes };
}

test('the session goes first, then Tversion and Tattach; msize is the smaller', async () => {
	const srv = new Server({ msize: 4096 + IOHDRSZ });
	const { fs } = await client(srv);
	assert.equal(srv.last.session, 'session good');
	assert.deepEqual(srv.seen.slice(0, 2), [100, 104]);
	assert.equal(fs.msize, 4096 + IOHDRSZ);
	assert.ok(fs.connected);
});

test('a refused session rejects connect with the close code', async () => {
	const srv = new Server();
	const fs = new Ws9p({ url: 'wss://x/9p/fs', session: 'stale', WebSocket: srv.socket() });
	await assert.rejects(fs.connect(), (e) => e.code === 4001 && /hungup/.test(e.message));
	assert.equal(fs.connected, false);
});

test('stat, readText, readdir and a walk deeper than MAXWELEM', async () => {
	const { fs } = await client(new Server());
	const d = await fs.stat('/usr/glenda/profile');
	assert.equal(d.name, 'profile');
	assert.equal(d.length, 26);
	assert.equal(typeof d.qid.path, 'string');
	assert.equal(await fs.readText('/usr/glenda/profile'), 'bind -a $home/bin/rc /bin\n');
	const names = (await fs.readdir('/usr/glenda')).map((x) => x.name).sort();
	assert.deepEqual(names, ['d0', 'profile']);
	const deep = '/usr/glenda/' + Array.from({ length: 20 }, (_, i) => 'd' + i).join('/') + '/leaf';
	assert.equal(await fs.readText(deep), 'deep');
	await assert.rejects(fs.stat('/usr/glenda/nothing'), /does not exist/);
	assert.equal(fs.fids.size, 0, 'no fid left behind');
});

test('writeFile in pieces of msize, publish renames with one wstat', async () => {
	const srv = new Server({ msize: 1024 + IOHDRSZ });
	const { fs } = await client(srv);
	const big = new Uint8Array(5000).map((_, i) => i & 0xff);
	await fs.writeFile('/usr/glenda/.upload-1', big, { perm: 0o600, excl: true, publish: { name: 'msg.jpg', gid: 'roomx', mode: String(0o640) } });
	await assert.rejects(fs.stat('/usr/glenda/.upload-1'), /does not exist/);
	const d = await fs.stat('/usr/glenda/msg.jpg');
	assert.equal(d.gid, 'roomx');
	assert.equal(d.mode, 0o640);
	assert.deepEqual(await fs.readFile('/usr/glenda/msg.jpg'), big);
	assert.ok(srv.seen.filter((t) => t === 118).length >= 5, 'written in msize pieces');
	await assert.rejects(fs.readFile('/usr/glenda/msg.jpg', { max: 100 }), /too large/);
	assert.equal(fs.fids.size, 0);
});

test('create with OEXCL fails on an existing name; without it truncates', async () => {
	const { fs } = await client(new Server());
	await assert.rejects(fs.create('/usr/glenda/profile', OWRITE | OEXCL, 0o644), /exists/);
	const { fid } = await fs.create('/usr/glenda/profile', OWRITE, 0o644);
	await fs.write(fid, 0, enc.encode('x'));
	await fs.close(fid);
	assert.equal(await fs.readText('/usr/glenda/profile'), 'x');
	const dir = await fs.create('/usr/glenda/room', OREAD, DMDIR | 0o750);
	await fs.close(dir.fid);
	assert.ok((await fs.stat('/usr/glenda/room')).mode & DMDIR);
	await fs.remove('/usr/glenda/room');
	await assert.rejects(fs.stat('/usr/glenda/room'), /does not exist/);
	assert.equal(fs.fids.size, 0);
});

test('concurrent calls have their own tags; a blocking read does not hold others up', async () => {
	const srv = new Server();
	const { fs } = await client(srv);
	const { fid } = await fs.open('/events', ORDWR);
	const waiting = fs.wait(fid, 0, 64);
	const texts = await Promise.all(Array.from({ length: 50 }, () => fs.readText('/usr/glenda/profile')));
	assert.equal(new Set(texts).size, 1);
	srv.post('dirty');
	assert.equal(dec.decode(await waiting), 'dirty');
	await fs.close(fid);
});

test('a lost connection rejects pending calls with its code, and connect starts over', async () => {
	const srv = new Server();
	const { fs, closes } = await client(srv);
	const { fid } = await fs.open('/events', ORDWR);
	const waiting = fs.wait(fid, 0, 64);
	srv.last.end(1011, 'file service ended');
	await assert.rejects(waiting, (e) => e.code === 1011 && /hungup/.test(e.message));
	assert.deepEqual(closes, [1011]);
	assert.equal(fs.connected, false);
	assert.equal(fs.fids.size, 0);
	await assert.rejects(fs.stat('/usr'), /hungup/);
	await fs.connect();
	assert.equal((await fs.stat('/usr')).name, 'usr');
});

test('disconnect closes with 1000', async () => {
	const srv = new Server();
	const { fs, closes } = await client(srv);
	fs.disconnect();
	assert.deepEqual(closes, [1000]);
	assert.equal(fs.connected, false);
});
