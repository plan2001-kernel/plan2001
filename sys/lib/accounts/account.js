// The accounts' page's client (account.html): auth/accountd's requests
// (sys/src/cmd/accounts/accountd.c) over this origin's /account
// WebSocket, never another's (a page that took the address from its URL
// could be made to relay someone's passkey to a stranger's server).
// A ceremony asks its challenge, makes the passkey, and sends its request
// on a new connection: a phone may end the first while another app makes
// the passkey, and accountd finds the challenge by the client data.
// Laiteavain (#107): WebCrypton ECDSA P-256 -avain, jota sivu ei voi lukea
// (non-extractable), IndexedDB:ssä tilin nimellä; se allekirjoittaa rivin
// "plan2001-device-v1 PURPOSE ORIGIN CHALLENGE" samalla yhteydellä.
'use strict';

const $ = (id) => document.getElementById(id);
const rpid = document.querySelector('meta[name="p2-rpid"]')?.content || location.hostname;
const cookie = 'p2session';

function b64u(buf) {
	let s = '';
	for (const b of new Uint8Array(buf)) s += String.fromCharCode(b);
	return btoa(s).replace(/\+/g, '-').replace(/\//g, '_').replace(/=+$/, '');
}
function unb64u(s) {
	s = s.replace(/-/g, '+').replace(/_/g, '/');
	const t = atob(s + '='.repeat((4 - s.length % 4) % 4));
	return Uint8Array.from(t, (c) => c.charCodeAt(0));
}
// a passkey's name: at most 64 bytes of UTF-8 (accountd's limit), whole characters
function label(s) {
	let t = s.trim();
	while (new TextEncoder().encode(t).length > 64) t = Array.from(t).slice(0, -1).join('');
	return t ? b64u(new TextEncoder().encode(t)) : '-';
}
const unlabel = (s) => (s === '-' ? '' : new TextDecoder().decode(unb64u(s)));

function status(text, bad) {
	$('status').textContent = text;
	$('status').className = bad ? 'bad' : '';
}
const fragment = (k) => new URLSearchParams(location.hash.slice(1)).get(k);
const when = (t) => (Number(t) ? new Date(Number(t) * 1000).toLocaleString() : 'never');
const pause = (ms) => new Promise((r) => setTimeout(r, ms));

// one connection's requests: ask(line) resolves to accountd's answer
function connect() {
	return new Promise((resolve, reject) => {
		const ws = new WebSocket(`${location.protocol === 'https:' ? 'wss:' : 'ws:'}//${location.host}/account`);
		const waiting = [];
		ws.onmessage = (e) => waiting.shift()?.resolve(String(e.data));
		ws.onclose = () => { for (const w of waiting.splice(0)) w.reject(new Error('the server ended the connection')); };
		ws.onerror = () => reject(new Error('no connection to the server'));
		ws.onopen = () => resolve({
			ask: (line) => new Promise((res, rej) => { waiting.push({ resolve: res, reject: rej }); ws.send(line); }),
			close: () => ws.close(),
		});
	});
}
async function once(line) {
	const c = await connect();
	try { return await c.ask(line); } finally { c.close(); }
}
function answer(a) {
	if (a.startsWith('error ')) throw new Error(a.slice(6));
	return a;
}

// the session: its token in a cookie this page reads (SameSite=Strict; Secure on https)
function token() {
	return document.cookie.split('; ').find((c) => c.startsWith(`${cookie}=`))?.slice(cookie.length + 1) || '';
}
function keep(tok, expires) {
	const secure = location.protocol === 'https:' ? '; Secure' : '';
	const age = tok ? Math.max(0, expires - Math.floor(Date.now() / 1000)) : 0;
	document.cookie = `${cookie}=${tok}; Max-Age=${age}; Path=/; SameSite=Strict${secure}`;
}

// --- laiteavaimet: IndexedDB p2dev, tilin nimi -> { priv: CryptoKey, spki } ---

function keys(mode, fn) {
	return new Promise((resolve, reject) => {
		const o = indexedDB.open('p2dev', 1);
		o.onupgradeneeded = () => o.result.createObjectStore('keys');
		o.onerror = () => reject(o.error);
		o.onsuccess = () => {
			const t = o.result.transaction('keys', mode);
			const q = fn(t.objectStore('keys'));
			t.oncomplete = () => { o.result.close(); resolve(q.result); };
			t.onerror = () => { o.result.close(); reject(t.error); };
		};
	});
}
const keyOf = (name) => keys('readonly', (s) => s.get(name));
const keepKey = (name, k) => keys('readwrite', (s) => s.put(k, name));
const keyNames = () => keys('readonly', (s) => s.getAllKeys());
const forgetKey = (name) => keys('readwrite', (s) => s.delete(name));
// avain talteen ennen kuin palvelin liittää sen tiliin: epäonnistuessa entinen palaa
async function withKey(name, k, fn) {
	const prev = await keyOf(name);
	await keepKey(name, k);
	// tilin ainoa tunniste ei saa kadota selaimen siivouksessa
	navigator.storage?.persist?.().catch(() => {});
	try {
		return await fn();
	} catch (e) {
		await (prev ? keepKey(name, prev) : forgetKey(name)).catch(() => {});
		throw e;
	}
}

async function newKey() {
	const k = await crypto.subtle.generateKey({ name: 'ECDSA', namedCurve: 'P-256' }, false, ['sign']);
	return { priv: k.privateKey, spki: b64u(await crypto.subtle.exportKey('spki', k.publicKey)) };
}
// "SPKI SIG ORIGIN": the key's answer to this connection's challenge
async function signed(k, purpose, chal) {
	const msg = new TextEncoder().encode(`plan2001-device-v1 ${purpose} ${location.origin} ${chal}`);
	const sig = await crypto.subtle.sign({ name: 'ECDSA', hash: 'SHA-256' }, k.priv, msg);
	return `${k.spki} ${b64u(sig)} ${location.origin}`;
}

async function signedIn(tok, who, expires, text) {
	keep(tok, Number(expires));
	await show(who);
	status(text);
	proceed();
}

// laitteen oletusnimi, kun nimeä ei anneta: käyttöjärjestelmä ja selain
// (esim. "Android, Firefox"); tilisivun laitelistassa nimen voi tunnistaa
function deviceName() {
	const u = navigator.userAgent;
	const os = /Android/.test(u) ? 'Android' : /iPhone|iPad/.test(u) ? 'iOS' : /Windows/.test(u) ? 'Windows'
		: /Mac OS X/.test(u) ? 'macOS' : /Linux/.test(u) ? 'Linux' : '';
	const br = /Firefox\//.test(u) ? 'Firefox' : /Edg\//.test(u) ? 'Edge' : /Chrome\//.test(u) ? 'Chrome'
		: /Safari\//.test(u) ? 'Safari' : '';
	return [os, br].filter(Boolean).join(', ');
}

async function enroll() {
	const invite = fragment('invite');
	const c = await connect();
	try {
		const [, chal, name] = answer(await c.ask(`challenge denroll ${invite}`)).split(' ');
		const k = await newKey();
		const [, tok, who, expires] = await withKey(name, k, async () =>
			answer(await c.ask(`denroll ${invite} ${await signed(k, 'enroll', chal)} ${label($('enrolllabel').value || deviceName())}`)).split(' '));
		history.replaceState(null, '', location.pathname);	// the invitation is used up
		await signedIn(tok, who, expires, `The account ${who} is made on this device.`);
	} finally { c.close(); }
}

async function dlogin(name) {
	const k = await keyOf(name);
	if (!k) throw new Error(`this device has no key for ${name}`);
	const c = await connect();
	try {
		const [, chal] = answer(await c.ask('challenge dlogin')).split(' ');
		const a = await c.ask(`dlogin ${await signed(k, 'login', chal)}`);
		// tililtä poistettu (tai palautuksessa korvattu) avain: tämä laite unohtaa sen
		if (a === 'error no such device key') {
			await forgetKey(name);
			await signinPage(false);
			throw new Error(`This device is no longer one of ${name}'s devices. Pair it again from another device of the account, or ask for an invitation.`);
		}
		const [, tok, who, expires] = answer(a).split(' ');
		// tili on nimetty uudelleen: avain uuden nimen alle
		if (who !== name) {
			await keepKey(who, k);
			await forgetKey(name);
		}
		await signedIn(tok, who, expires, `Signed in as ${who}.`);
	} finally { c.close(); }
}

// --- passkeyt: vanhan tilin kirjautuminen, jonka jälkeen tämän laitteen avain (siirtymä) ---

const hints = (hint) => (hint ? [hint] : []);

async function login(hint) {
	const c = await connect();
	let tok, who, expires;
	try {
		const [, chal] = answer(await c.ask('challenge login')).split(' ');
		const cred = await navigator.credentials.get({ publicKey: {
			challenge: unb64u(chal), rpId: rpid, userVerification: 'required', hints: hints(hint), timeout: 110000,
		} });
		const r = cred.response;
		const handle = r.userHandle && r.userHandle.byteLength ? b64u(r.userHandle) : '-';
		[, tok, who, expires] = answer(await once(`login ${b64u(cred.rawId)} ${b64u(r.authenticatorData)} ${b64u(r.clientDataJSON)} ${b64u(r.signature)} ${handle}`)).split(' ');
	} finally { c.close(); }
	keep(tok, Number(expires));
	if (!(await keyOf(who))) {
		const k = await newKey();
		const d = await connect();
		try {
			const [, chal] = answer(await d.ask(`challenge dadd ${tok}`)).split(' ');
			await withKey(who, k, async () => answer(await d.ask(`dadd ${tok} ${await signed(k, 'add', chal)} -`)));
		} finally { d.close(); }
	}
	await signedIn(tok, who, expires, `Signed in as ${who}; this device's key is kept.`);
}

// --- toinen laite: tämä laite näyttää linkin ja hyväksyy, uusi laite tekee oman avaimensa ---

let pairing = null;

async function pairNew() {
	const tok = token();
	const name = $('accountname').textContent;
	const k = await keyOf(name);
	if (!k) throw new Error('this device has no key of the account: sign in again');
	const [, code] = answer(await once(`pair new ${tok}`)).split(' ');
	const p = { code, done: false };
	if (pairing) pairing.done = true;
	pairing = p;
	$('pairlink').textContent = `${location.origin}${location.pathname}#pair=${code}`;
	$('pairshow').hidden = false;
	$('pairwait').hidden = false;
	$('pairapprove').hidden = true;
	status('');
	$('pairno').onclick = () => run(async () => {
		p.done = true;
		await once(`pair cancel ${tok} ${code}`);
		$('pairshow').hidden = true;
		status('The pairing is cancelled.');
	});
	$('pairyes').onclick = () => run(async () => {
		const c = await connect();
		try {
			const [, chal] = answer(await c.ask(`challenge pair ${tok} ${code}`)).split(' ');
			answer(await c.ask(`pair dapprove ${tok} ${code} ${await signed(k, 'pair', chal)}`));
		} finally { c.close(); }
		$('pairapprove').hidden = true;
		$('pairwait').hidden = false;
		status('Approved: the other device makes its key.');
	});
	while (!p.done) {
		const [, st, num] = answer(await once(`pair status ${tok} ${code}`)).split(' ');
		if (p.done) break;
		if (st === 'claimed' && $('pairapprove').hidden) {
			$('pairnumber').textContent = num;
			$('pairwait').hidden = true;
			$('pairapprove').hidden = false;
		} else if (st === 'done' || st === 'gone') {
			p.done = true;
			$('pairshow').hidden = true;
			await show(name);
			status(st === 'done' ? 'The device is added.' : 'The pairing has ended.', st !== 'done');
			break;
		}
		await pause(2000);
	}
}

async function pairClaim(code) {
	history.replaceState(null, '', location.pathname);	// a code is claimed once
	const [, key, confirm, name] = answer(await once(`pair claim ${code}`)).split(' ');
	$('pairname').textContent = name;
	$('pairconfirm').textContent = confirm;
	$('pairing').hidden = false;
	status('Waiting for the approval…');
	for (;;) {
		const [, st] = answer(await once(`pair wait ${key}`)).split(' ');
		if (st === 'approved') break;
		if (st === 'gone') throw new Error('the pairing has ended');
		await pause(2000);
	}
	const k = await newKey();
	const c = await connect();
	try {
		const [, chal] = answer(await c.ask(`challenge pairadd ${key}`)).split(' ');
		const [, tok, who, expires] = await withKey(name, k, async () =>
			answer(await c.ask(`pair dadd ${key} ${await signed(k, 'pairadd', chal)} ${label($('pairlabel').value)}`)).split(' '));
		$('pairing').hidden = true;
		await signedIn(tok, who, expires, `This device is added to ${who}.`);
	} finally { c.close(); }
}

// --- palautus: uusi laite odottamaan; tilin laitteet näkevät ja voivat perua ---

async function recover() {
	const code = fragment('recover');
	const c = await connect();
	try {
		const [, chal, name] = answer(await c.ask(`challenge drecover ${code}`)).split(' ');
		const k = await newKey();
		const [, , due] = await withKey(name, k, async () =>
			answer(await c.ask(`drecover ${code} ${await signed(k, 'recover', chal)} ${label($('recoverlabel').value)}`)).split(' '));
		history.replaceState(null, '', location.pathname);
		$('recover').hidden = true;
		status(`This device becomes ${name}'s at ${when(due)}, unless the recovery is cancelled. Open this page then to sign in.`);
	} finally { c.close(); }
}

async function showRecovery() {
	const [, st, by, t] = answer(await once(`recovery ${token()}`)).split(' ');
	$('recovery').hidden = st === 'none';
	if (st === 'pending')
		$('recoverytext').textContent = `A recovery of this account${by !== '-' ? `, started by ${by},` : ''} takes effect at ${when(t)}: another device then becomes its only one. Cancel it unless you asked for it.`;
	else if (st === 'open')
		$('recoverytext').textContent = `A recovery of this account was started${by !== '-' ? ` by ${by}` : ''}; its code is valid until ${when(t)}.`;
}

// --- tili ---

async function revoke(h) {
	answer(await once(`revoke ${token()} ${h}`));
	await show($('accountname').textContent);
	status('The device is removed.');
}

async function show(name) {
	for (const s of ['enroll', 'signin', 'pairing', 'recover']) $(s).hidden = true;
	$('account').hidden = false;
	$('accountname').textContent = name;
	const lines = answer(await once(`creds ${token()}`)).split('\n').slice(1);
	const ul = $('creds');
	ul.replaceChildren();
	for (const l of lines) {
		const [h, , lab, created, last, , kind] = l.split(' ');
		const li = document.createElement('li');
		li.dataset.cred = h;
		li.dataset.kind = kind || 'passkey';
		// solmuina, ei innerHTML:nä: sivu toimii Trusted Typesin (CSP) alla
		const span = document.createElement('span');
		const text = document.createElement('span');
		text.textContent = `${unlabel(lab) || 'device'} (${kind === 'pending' ? 'waiting for the recovery' : kind || 'passkey'})`;
		const used = document.createElement('small');
		used.textContent = `made ${when(created)}, last used ${when(last)}`;
		span.append(text, document.createElement('br'), used);
		li.append(span);
		if (kind !== 'pending') {
			const b = document.createElement('button');
			b.textContent = 'Remove';
			b.onclick = () => run(() => revoke(h));
			li.append(b);
		}
		ul.append(li);
	}
	await showRecovery();
}

// a service that sent the user here puts its link (#continue) on the page: back there once signed in
function proceed() {
	const next = $('continue');
	if (next) location.assign(next.href);
}

async function run(fn) {
	status('…');
	try { await fn(); } catch (e) { status(e.message || String(e), true); }
}

// kirjautumissivu: tämän laitteen tilit; yksi kirjautuu heti (auto)
async function signinPage(auto = true) {
	$('signin').hidden = false;
	$('passkey').hidden = !window.PublicKeyCredential;
	const names = await keyNames();
	const box = $('devices');
	box.replaceChildren();
	for (const n of names) {
		const b = document.createElement('button');
		b.className = 'main';
		b.textContent = `Sign in as ${n}`;
		b.onclick = () => run(() => dlogin(n));
		box.append(b);
	}
	if (!names.length) {
		const p = document.createElement('p');
		p.textContent = 'This device has no account.  An invitation, or another device of your account, adds one.';
		box.append(p);
	}
	if (auto && names.length === 1) await run(() => dlogin(names[0]));
}

async function start() {
	if (!window.crypto?.subtle || !window.indexedDB) {
		status('This page needs a secure connection (HTTPS) to keep this device\'s key.', true);
		return;
	}
	for (const b of document.querySelectorAll('button[data-op="login"]')) b.onclick = () => run(() => login(b.dataset.hint));
	$('enrollbutton').onclick = () => run(enroll);
	$('recoverbutton').onclick = () => run(recover);
	$('pairnew').onclick = () => run(pairNew);
	$('recoverycancel').onclick = () => run(async () => {
		answer(await once(`recovery cancel ${token()}`));
		await show($('accountname').textContent);
		status('The recovery is cancelled.');
	});
	$('logout').onclick = () => run(async () => {
		await once(`logout ${token()}`).catch(() => {});
		keep('', 0);
		$('account').hidden = true;
		status('Signed out.');
		await signinPage(false);	// ei heti takaisin sisään
	});
	const invite = fragment('invite');
	if (invite) {
		$('enroll').hidden = false;
		await run(async () => {
			// the name only: the challenge is asked again when the key is made
			const [, , name] = answer(await once(`challenge denroll ${invite}`)).split(' ');
			$('enrollname').textContent = name;
			status('');
			// #invite=CODE&auto: palvelu (Room) kysyi jo nimen; tili tehdään heti,
			// laitteen nimenä deviceName(), ja #continue vie takaisin palveluun
			if (fragment('auto') !== null) {
				$('enroll').hidden = true;
				status(`Making the account ${name} on this device…`);
				await enroll();
			}
		});
		return;
	}
	const pair = fragment('pair');
	if (pair) {
		await run(() => pairClaim(pair));
		return;
	}
	const rec = fragment('recover');
	if (rec) {
		$('recover').hidden = false;
		await run(async () => {
			const [, , name] = answer(await once(`challenge drecover ${rec}`)).split(' ');
			$('recovername').textContent = name;
			status('');
		});
		return;
	}
	if (token()) {
		try {
			const [, who] = answer(await once(`session ${token()}`)).split(' ');
			await show(who);
			return;
		} catch { keep('', 0); }
	}
	await signinPage();
}

start();
