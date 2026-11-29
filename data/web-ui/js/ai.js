// ai.js - the script of ai.html: the access AI clients in the home network
// have to the box at /mcp, and the connections that hold a token for it
//
// Copyright (C) 2026 Thilo Graf
// License: GPL-2.0-or-later
//
// Every route it uses needs the system level (GET and PUT /api/v1/ai/settings,
// GET /api/v1/ai/groups, GET, POST, PATCH and DELETE /api/v1/ai/clients), so
// its first read asks for a sign-in where the box refuses it. A token is in the
// answer that makes it and in no other: the page shows it in one dialog and
// keeps it nowhere else, so it is gone once that dialog closes.

// What a connection may do, as the scopes it is made with; each level takes the
// ones below it, and a connection is named by the highest it has.
var AI_LEVELS = [
	{level: 'read', scopes: 'read', key: 'ai.level_read', en: 'Read',
	 what: 'ai.level_read_what', whatEn: 'Only reads: it is offered no tool that changes anything.'},
	{level: 'write', scopes: 'read write', key: 'ai.level_write', en: 'Write',
	 what: 'ai.level_write_what', whatEn: 'Also the tools that change something, such as switching the channel or setting a timer.'},
	{level: 'system', scopes: 'read write system', key: 'ai.level_system', en: 'System',
	 what: 'ai.level_system_what', whatEn: 'Also the tools only the owner may use, where its groups hold any.'}
];

// The tool groups by the keys the box names them by: their name and what their
// tools do. A group the box offers and this table does not know is shown by its key.
var AI_GROUPS = {
	programme: ['ai.group_programme', 'Programme', 'ai.group_programme_what', 'What is on now and later, the guide, the channels and their logos'],
	timers: ['ai.group_timers', 'Timers', 'ai.group_timers_what', 'The timers: lists them, sets and changes them'],
	recordings: ['ai.group_recordings', 'Recordings', 'ai.group_recordings_what', 'The recordings and their details; plays a finished one on the TV and starts the time shift'],
	control: ['ai.group_control', 'Control', 'ai.group_control_what', 'Switches the channel and between TV and radio, reads and sets the volume, takes screenshots, shows messages on the TV and, at the level System, puts the box into standby and wakes it'],
	bouquets: ['ai.group_bouquets', 'Bouquets', 'ai.group_bouquets_what', 'The bouquets: lists them, makes, renames, moves, hides and locks them, and sets their channels'],
	status: ['ai.group_status', 'Box state', 'ai.group_status_what', 'The box, its storage, reception, tuners, plugins and settings'],
	removals: ['ai.group_removals', 'Removals', 'ai.group_removals_what', 'Ends a running recording or the time shift and deletes timers, finished recordings and bouquets: what is removed is gone']
};

/* Own words for the refusals of these routes, by code, or by code and status
   where one code means two things; the box's own reason follows them (aiWords).
   Any other refusal is told as on every page (webuiErrText). */
var AI_REFUSALS = {
	'webserver-not-configured.409': ['ai.err_restoring', 'Settings put back from a backup are waiting for the restart that reads them, and the box writes nothing until then.'],
	'webserver-not-configured.500': ['ai.err_unwritten', 'The box could not write its access file.'],
	'no-room-for-a-result': ['ai.err_full', 'The box keeps 32 connections at most: revoke one before making another.'],
	'bad-string': ['ai.err_name', 'The name takes 1 to 64 bytes and no control characters.'],
	'not-a-listed-value': ['ai.err_level', 'The box did not take the level chosen.'],
	'unknown-group': ['ai.err_group', 'The box offers no tool in one of the groups chosen: load the page anew.'],
	'no-such-name': ['ai.err_gone', 'This connection is no longer there: it was revoked meanwhile.']
};

/* What stays in effect where a change that takes access away could not be
   written to the access file: the box puts it in effect first, and a restart
   reads the file again. Then what puts it into the file: a switch is written
   with every change of the switches, the connections with every change of
   them. */
var AI_ANYWAY = {
	off: ['ai.err_off_anyway', 'The access is off all the same, but the file still has it on: a restart would switch it on again.',
		'ai.err_off_again', 'Write it again with the button below once the box can.'],
	revoke: ['ai.err_revoke_anyway', 'The token no longer counts all the same, but the file still names it: a restart would let it count again.',
		'ai.err_next_clients', 'The next change to the connections that the box can write puts this into the file as well.'],
	narrow: ['ai.err_narrow_anyway', 'The groups taken away are gone all the same, but the file still names them: a restart would give them back.',
		'ai.err_next_clients', 'The next change to the connections that the box can write puts this into the file as well.']
};

var AI_REVOKE_SVG = '<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" aria-hidden="true" focusable="false"><circle cx="12" cy="12" r="9"/><path d="M5.6 5.6l12.8 12.8"/></svg>';

var aiSettings = null;	// the settings in effect, as last read or written
var aiGroups = null;	// the groups the box offers, once read
var aiClients = null;	// the connections as last read: never a token
var aiClientsRead = 0;	// counts the reads of the list, so only the newest is drawn
var aiSwitching = false;	// a write of the switch is under way

// ---- words ----------------------------------------------------------------

function aiLevelOf(scopes) {
	scopes = scopes || [];
	return scopes.indexOf('system') >= 0 ? 'system' : scopes.indexOf('write') >= 0 ? 'write' : 'read';
}

function aiLevel(level) {
	return AI_LEVELS.filter(function(l) { return l.level === level; })[0] || AI_LEVELS[0];
}

function aiLevelName(level) {
	var l = aiLevel(level);
	return webuiL(l.key, l.en);
}

function aiLevelRank(level) {
	return AI_LEVELS.indexOf(aiLevel(level));
}

function aiGroupName(key) {
	var g = AI_GROUPS[key];
	return g ? webuiL(g[0], g[1]) : key;
}

function aiGroupWhat(key) {
	var g = AI_GROUPS[key];
	return g ? webuiL(g[2], g[3]) : '';
}

// A moment of the box, in the page's language
function aiWhen(sec) {
	try {
		return new Date(sec * 1000).toLocaleString(document.documentElement.lang || 'en',
			{dateStyle: 'medium', timeStyle: 'short'});
	} catch (e) {
		return new Date(sec * 1000).toLocaleString();
	}
}

/* A refusal in words: {text, detail}. text is the page's own words where it
   has them, else what every page says; for a change that was not written, what
   stays in effect all the same (anyway: off, revoke, narrow) and what to do.
   detail is the box's own reason, where it says more than text. */
function aiWords(e, anyway, added) {
	if (!e || e.cancelled || !e.status)
		return {text: webuiErrText(e), detail: ''};
	var own = AI_REFUSALS[e.code + '.' + e.status] || AI_REFUSALS[e.code];
	var text = own ? webuiL(own[0], own[1]) : webuiErrText(e);
	if (e.code === 'webserver-not-configured') {
		var still = anyway && AI_ANYWAY[anyway];
		if (still)
			text += ' ' + webuiL(still[0], still[1]);
		if (still && added)
			text += ' ' + webuiL('ai.err_none_added', 'No group was added.');
		if (!still)
			text += ' ' + webuiL('ai.err_nothing', 'Nothing was changed.');
		text += ' ' + (e.status === 409 ? webuiL('ai.err_after_restart', 'Make the change again after the restart.')
			: still ? webuiL(still[2], still[3]) : webuiL('ai.err_try_again', 'Try again in a moment.'));
	}
	return {text: text, detail: e.message && e.message !== text ? e.message : ''};
}

// Whether a refusal left a change that takes access away in effect all the same
function aiStillInEffect(e) {
	return !!e && e.code === 'webserver-not-configured' && (e.status === 409 || e.status === 500);
}

// Shows words in a note of the page (or of a dialog); null takes them away
function aiSay(el, words) {
	if (!el)
		return;
	el.replaceChildren();
	if (!words) {
		el.hidden = true;
		return;
	}
	el.append(words.text);
	if (words.detail)
		el.append(webuiEl('small', {}, webuiL('ai.box_says', 'The box says: %s').replace('%s', function() { return words.detail; })));
	el.hidden = false;
}

/* A change went through: the box has written what is in effect, the switches
   with a change of the switches (which), the connections with a change of the
   connections, so no note of an earlier change of them that was not written
   holds any more */
function aiWritten(which) {
	aiSay(document.getElementById(which === 'switch' ? 'aiSwitchSaid' : 'aiClientsSaid'), null);
}

// ---- the access -------------------------------------------------------------

function aiShowAccess() {
	var s = aiSettings;
	// the one switch says whether /mcp answers: both of the box's switches on
	var on = !!(s.enabled && s.allow_lan);
	document.getElementById('aiEnabled').checked = on;
	var pill = document.getElementById('aiState');
	pill.className = 'webui-pill' + (on ? ' ok' : '');
	pill.textContent = on ? webuiL('ai.on', 'On') : webuiL('ai.off', 'Off');
	pill.hidden = false;
	document.getElementById('aiLanOff').hidden = !(s.enabled && !s.allow_lan);
	var pw = document.getElementById('aiPassword');
	pw.className = 'webui-pill ' + (s.default_password ? 'warn' : 'ok');
	pw.textContent = s.default_password ? webuiL('ai.password_owed', 'Not your own yet') : webuiL('ai.password_own', 'Your own');
	document.getElementById('aiPasswordOwed').hidden = !s.default_password;
	document.getElementById('aiAccessState').replaceChildren();
	document.getElementById('aiAccess').hidden = false;
}

/* Switched on, both switches go on, so the switch means what it says; switched
   off, only enabled goes off. A refusal says why, and the switch shows what is
   in effect then, read again. Switched off where the file could not be
   written, the access is off all the same: the note offers to write it again
   (again, the button that does). One write at a time: the switch is a field
   and is disabled meanwhile, the button says it is unavailable, and a press
   while a write is under way does nothing. */
async function aiSwitch(ev, again) {
	if (aiSwitching)
		return;
	aiSwitching = true;
	var input = document.getElementById('aiEnabled');
	var want = ev ? input.checked : false;
	// the button that writes it again goes with its note: the switch takes the focus
	var focused = document.activeElement === input || !ev;
	var note = document.getElementById('aiSwitchSaid');
	input.disabled = true;
	if (again)
		again.setAttribute('aria-disabled', 'true');
	try {
		var answer = await webuiV1('PUT', '/ai/settings', {body: want ? {enabled: true, allow_lan: true} : {enabled: false}});
		if (answer && answer.ai)
			aiSettings = answer.ai;
		aiWritten('switch');
		webuiShowToast(want ? webuiL('ai.switched_on', 'AI access switched on') : webuiL('ai.switched_off', 'AI access switched off'));
	} catch (e) {
		if (!e.cancelled) {
			aiSay(note, aiWords(e, want ? null : 'off'));
			if (!want && e.status === 500 && aiStillInEffect(e))
				note.appendChild(webuiEl('button', {type: 'button', className: 'webui-btn',
					on: {click: function(e) { aiSwitch(null, e.currentTarget); }}}, webuiL('ai.write_again', 'Write it again')));
		}
		await aiReadSettings(true);
	} finally {
		aiSwitching = false;
		input.disabled = false;
		if (again)
			again.removeAttribute('aria-disabled');
		if (aiSettings)
			aiShowAccess();
		if (focused)
			input.focus();
	}
}

/* The settings: at load with a sign-in where the box asks for one, later
   quietly. A box without the AI access says so and the page offers nothing
   more. Resolves whether they were read. */
async function aiReadSettings(quiet) {
	var state = document.getElementById('aiAccessState');
	try {
		var s = quiet ? await _webuiV1Read('/ai/settings') : await webuiV1('GET', '/ai/settings');
		if (!s)
			return false;
		aiSettings = s;
		aiShowAccess();
		return true;
	} catch (e) {
		if (quiet)
			return false;
		if (e.status === 404) {
			state.replaceChildren(webuiState('empty', webuiL('ai.absent', 'No AI access on this box'),
				webuiL('ai.absent_text', 'The software of this box was built without it.')));
			return false;
		}
		state.replaceChildren(webuiStateFor(e, {retry: aiStart, title: webuiL('ai.access_unread', 'The access could not be read')}));
		return false;
	}
}

// ---- the groups -------------------------------------------------------------

async function aiReadGroups() {
	if (aiGroups)
		return aiGroups;
	var d = await webuiV1('GET', '/ai/groups');
	aiGroups = (d && d.groups) || [];
	return aiGroups;
}

/* The groups as boxes to tick, those in chosen ticked: each with what its tools
   do, how many there are and about how much of a model's context their
   definitions take, and the sum of those ticked below them. A group whose least
   demanding tool needs more than the level of the connection says so: a
   connection at that level is offered none of its tools. Answers {node, keys(),
   level(name)}: the fieldset, the keys ticked and a way to tell it the level. */
function aiGroupsField(chosen, level) {
	var rows = [];
	var cost = webuiEl('p', {className: 'webui-ai-cost', attrs: {'aria-live': 'polite'}});
	var list = webuiEl('ul', {className: 'webui-ai-choices'});
	(aiGroups || []).forEach(function(g) {
		var id = 'ai-group-' + g.key;
		var count = (g.tools || []).length;
		var needs = webuiEl('span', {className: 'webui-ai-needs'});
		var box = webuiEl('input', {type: 'checkbox', id: id, value: g.key, checked: chosen.indexOf(g.key) >= 0,
			attrs: {'aria-describedby': id + '-what'}, on: {change: function() { sum(); }}});
		var what = [aiGroupWhat(g.key),
			(count === 1 ? webuiL('ai.group_cost_one', '1 tool, about %t tokens')
				: webuiL('ai.group_cost', '%n tools, about %t tokens').replace('%n', function() { return webuiNumber(count); }))
				.replace('%t', function() { return webuiNumber(g.approx_tokens || 0); })].filter(Boolean).join(' · ');
		list.appendChild(webuiEl('li', {},
			box,
			webuiEl('label', {htmlFor: id}, aiGroupName(g.key)),
			webuiEl('small', {id: id + '-what'}, what, needs)));
		rows.push({group: g, box: box, needs: needs});
	});
	var sum = function() {
		var total = 0;
		rows.forEach(function(r) { if (r.box.checked) total += r.group.approx_tokens || 0; });
		cost.textContent = webuiL('ai.groups_cost', 'Chosen: about %t tokens of a model\'s context').replace('%t', function() { return webuiNumber(total); });
	};
	var tell = function(name) {
		rows.forEach(function(r) {
			var least = r.group.least || 'read';
			var short = aiLevelRank(least) > aiLevelRank(name);
			r.needs.replaceChildren();
			if (least === 'read')
				return;
			r.needs.append(' · ', webuiEl('span', {className: short ? 'webui-ai-short' : ''},
				(short ? webuiL('ai.group_needs_short', 'needs %s: a connection at %l is offered none of its tools')
					: webuiL('ai.group_needs', 'needs %s')).replace('%s', function() { return aiLevelName(least); }).replace('%l', function() { return aiLevelName(name); })));
		});
	};
	var field = webuiEl('fieldset', {},
		webuiEl('legend', {}, webuiL('ai.groups', 'Tool groups')),
		rows.length ? list : webuiEl('p', {className: 'webui-text-muted'}, webuiL('ai.groups_none_offered', 'This box offers no tool groups.')),
		cost);
	sum();
	tell(level);
	return {
		node: field,
		keys: function() { return rows.filter(function(r) { return r.box.checked; }).map(function(r) { return r.group.key; }); },
		level: tell
	};
}

// ---- the connections --------------------------------------------------------

function aiClientById(id) {
	return (aiClients || []).filter(function(c) { return c.id === id; })[0] || null;
}

function aiClientRow(c) {
	var nameId = 'ai-client-' + c.id;
	var groups = (c.groups || []).map(aiGroupName).join(', ') || webuiL('ai.groups_no', 'no tool groups');
	var label = webuiL('ai.groups_of', 'Groups of %s').replace('%s', function() { return c.name; });
	return webuiEl('li', {data: {id: c.id}},
		webuiEl('div', {className: 'webui-ai-client-main'},
			webuiEl('h3', {className: 'webui-ai-client-name', id: nameId}, c.name),
			webuiEl('p', {className: 'webui-ai-client-meta'},
				webuiEl('span', {className: 'webui-pill'}, aiLevelName(aiLevelOf(c.scopes))),
				webuiEl('span', {}, groups)),
			webuiEl('dl', {className: 'webui-kv'},
				webuiEl('dt', {}, webuiL('ai.made', 'Made')),
				webuiEl('dd', {}, c.created ? aiWhen(c.created) : '–'),
				webuiEl('dt', {}, webuiL('ai.last_used', 'Last used')),
				webuiEl('dd', {}, c.last_used ? aiWhen(c.last_used) : webuiL('ai.not_used', 'Not since the box started')))),
		webuiEl('div', {className: 'webui-ai-client-acts'},
			webuiEl('button', {type: 'button', className: 'webui-btn', title: label, attrs: {'aria-label': label, 'data-act': 'groups'},
				on: {click: function() { aiRegroup(c.id); }}}, webuiL('ai.groups_btn', 'Groups')),
			webuiMenuButton(webuiL('bq.more', 'More for %s').replace('%s', function() { return c.name; }), [
				{label: webuiL('ai.revoke', 'Revoke'), icon: AI_REVOKE_SVG, danger: true, onClick: function() { aiRevoke(c.id); }}])));
}

function aiShowClients() {
	var list = document.getElementById('aiClients');
	var state = document.getElementById('aiClientsState');
	var count = document.getElementById('aiCount');
	var items = aiClients || [];
	count.textContent = webuiNumber(items.length);
	count.hidden = !items.length;
	if (!items.length) {
		list.hidden = true;
		list.replaceChildren();
		state.replaceChildren(webuiState('empty', webuiL('ai.none', 'No connections yet'),
			webuiL('ai.none_text', 'Make one for each AI client: it gets a token of its own, which it presents at /mcp.'),
			{action: {label: webuiL('ai.new', 'New connection'), onClick: aiNew}}));
		return;
	}
	state.replaceChildren();
	list.hidden = false;
	webuiSync(list, items, function(c) { return c.id; }, aiClientRow);
}

/* The list: at load with a sign-in where the box asks for one, later quietly. A
   read that fails after one answered leaves what is shown. Resolves whether the
   list was read. */
async function aiReadClients(quiet) {
	var n = ++aiClientsRead;
	try {
		var d = quiet ? await _webuiV1Read('/ai/clients') : await webuiV1('GET', '/ai/clients');
		if (n !== aiClientsRead)
			return true;
		if (!d)
			return false;
		aiClients = d.clients || [];
		aiShowClients();
		return true;
	} catch (e) {
		if (n === aiClientsRead && !quiet && aiClients === null)
			document.getElementById('aiClientsState').replaceChildren(webuiStateFor(e, {retry: function() { aiReadClients(); },
				title: webuiL('ai.clients_unread', 'The connections could not be read')}));
		return false;
	}
}

/* The Groups button of the row of a connection, which a list drawn anew may have
   replaced: the row is found by comparing its id, and where it went, the focus
   goes where aiFocusAfter puts it */
function aiFocusRow(id) {
	var row = Array.prototype.filter.call(document.querySelectorAll('#aiClients > li'), function(li) {
		return li.dataset.id === id;
	})[0];
	var btn = row ? row.querySelector('[data-act="groups"]') : null;
	if (btn)
		btn.focus();
	else
		aiFocusAfter();
}

// Where the focus goes when what had it went with the list drawn anew
function aiFocusAfter() {
	var at = document.activeElement;
	if (at && at !== document.body && document.contains(at))
		return;
	var next = document.querySelector('#aiClients:not([hidden]) [data-act="groups"]') || document.getElementById('aiNew');
	if (next && !next.hidden)
		next.focus();
}

// The note under a dialog's fields, for what the box refused; id where a field names it
function aiSheetNote(id) {
	return webuiEl('p', {className: 'webui-ai-said', id: id || null, attrs: {role: 'alert'}, hidden: true});
}

/* A new connection: its name, its level and its groups, the box's default
   groups ticked. The token the box answers with is shown once (aiShowToken). */
async function aiNew() {
	try {
		await aiReadGroups();
	} catch (e) {
		webuiToastError(webuiL('ai.new', 'New connection'), e);
		return;
	}
	var name = webuiEl('input', {type: 'text', id: 'aiName', attrs: {maxlength: '64', autocomplete: 'off', spellcheck: 'false',
		'aria-describedby': 'aiNameHint'}});
	var levels = webuiEl('ul', {className: 'webui-ai-choices'});
	var groups = aiGroupsField(aiGroups.filter(function(g) { return g['default']; }).map(function(g) { return g.key; }), 'read');
	AI_LEVELS.forEach(function(l, i) {
		var id = 'ai-level-' + l.level;
		levels.appendChild(webuiEl('li', {},
			webuiEl('input', {type: 'radio', id: id, value: l.level, checked: i === 0, attrs: {name: 'aiLevel', 'aria-describedby': id + '-what'},
				on: {change: function() { groups.level(l.level); }}}),
			webuiEl('label', {htmlFor: id}, webuiL(l.key, l.en)),
			webuiEl('small', {id: id + '-what'}, webuiL(l.what, l.whatEn))));
	});
	var note = aiSheetNote('aiNameSaid');
	var form = webuiEl('form', {className: 'webui-ai-form', attrs: {novalidate: ''}},
		webuiEl('label', {htmlFor: 'aiName'}, webuiL('ai.name', 'Name')),
		name,
		webuiEl('small', {id: 'aiNameHint'}, webuiL('ai.name_hint', 'What the client is, as the list shows it: "Claude Code on the laptop", say.')),
		webuiEl('fieldset', {}, webuiEl('legend', {}, webuiL('ai.level', 'Level')), levels),
		groups.node,
		note);
	var busy = false;
	var make = async function(sheet) {
		if (busy)
			return;
		// a field marked as refused is described by the note as well, until the next try
		var said = function(text, field) {
			aiSay(note, !text ? null : typeof text === 'string' ? {text: text, detail: ''} : text);
			name.removeAttribute('aria-invalid');
			name.setAttribute('aria-describedby', 'aiNameHint');
			if (field) {
				field.setAttribute('aria-invalid', 'true');
				field.setAttribute('aria-describedby', 'aiNameHint aiNameSaid');
				field.focus();
			}
		};
		var title = name.value.trim();
		if (!title)
			return said(webuiL('ai.name_empty', 'Give the connection a name, so the list tells it apart.'), name);
		if (new TextEncoder().encode(title).length > 64)
			return said(webuiL('ai.name_long', 'The name takes 64 bytes at most; a letter such as ä takes two.'), name);
		var level = (levels.querySelector('input:checked') || {}).value || 'read';
		busy = true;
		said('');
		try {
			var made = await webuiV1('POST', '/ai/clients', {body: {name: title, scopes: aiLevel(level).scopes, groups: groups.keys().join(' ')}});
			busy = false;
			sheet.close('made');
			aiWritten('clients');
			aiShowToken(made);
			made = null;
			aiReadClients(true);
		} catch (e) {
			busy = false;
			if (!e.cancelled)
				said(aiWords(e), e.code === 'bad-string' ? name : null);
		}
	};
	name.addEventListener('keydown', function(e) {
		if (e.key === 'Enter') {
			e.preventDefault();
			make(sheetOf);
		}
	});
	form.addEventListener('submit', function(e) { e.preventDefault(); });
	var sheetOf = webuiSheet({
		title: webuiL('ai.new', 'New connection'),
		body: form,
		actions: [
			{label: webuiL('msg.cancel', 'Cancel'), value: 'cancel'},
			{label: webuiL('ai.make', 'Make token'), primary: true, keepOpen: true, onClick: function(sheet) { make(sheet); }}
		]
	});
}

/* The token of a connection just made, shown this once with a button that
   copies it. It is held by this dialog alone: its field is emptied and the
   reference let go when the dialog closes, and the dialog leaves the page.
   A click beside the dialog leaves it open, as the token cannot be shown
   again; Escape, its close button and Done close it. Opened from the list's
   empty state, the button it came from is gone with the list's first row, and
   the focus goes on from there (aiFocusAfter). */
function aiShowToken(made) {
	var token = made.token;
	made.token = '';
	var field = webuiEl('textarea', {id: 'aiToken', value: token,
		attrs: {readonly: '', rows: '2', spellcheck: 'false', autocomplete: 'off', 'aria-describedby': 'aiTokenOnce'},
		on: {focus: function() { this.select(); }}});
	var said = webuiEl('p', {className: 'webui-ai-copied', attrs: {role: 'status'}});
	var copy = webuiEl('button', {type: 'button', className: 'webui-btn primary', id: 'aiTokenCopy', attrs: {autofocus: ''},
		on: {click: async function() {
			var done = !!token && await webuiCopyText(token);
			said.textContent = done ? webuiL('ai.token_copied', 'Copied.')
				: webuiL('ai.token_copy_refused', 'The browser did not allow copying: the token is selected, copy it with Ctrl+C.');
			if (!done) {
				field.focus();
				field.select();
			}
		}}}, webuiMarkup(WEBUI_COPY_SVG), webuiEl('span', {}, webuiL('ai.token_copy', 'Copy')));
	webuiSheet({
		title: webuiL('ai.token_title', 'Token for %s').replace('%s', function() { return made.name || ''; }),
		body: [
			webuiEl('p', {id: 'aiTokenOnce'}, webuiEl('strong', {}, webuiL('ai.token_once', 'Shown this once.')), ' ',
				webuiL('ai.token_once_why', 'The box keeps only a digest of it and cannot show it again: copy it now and give it to the AI client.')),
			webuiEl('label', {htmlFor: 'aiToken'}, webuiL('ai.token', 'Token')),
			webuiEl('div', {className: 'webui-ai-token'}, field, copy),
			said,
			webuiEl('p', {className: 'webui-text-muted'}, webuiL('ai.token_use', 'The client sends it with every request, in the header Authorization: Bearer and the token, from the home network only. It opens nothing but /mcp.'))
		],
		actions: [{label: webuiL('ai.token_done', 'Done'), value: 'done', primary: true}],
		keepOnClickBeside: true,
		onClose: function() {
			field.value = '';
			token = '';
			aiFocusAfter();
		}
	});
}

/* The groups of one connection, changed in a dialog: in effect from its next
   request on, with the token it has. Groups taken away are gone before the box
   writes the file, so a refusal of the write may leave them gone all the same:
   the dialog closes then, and the page says what is in effect. */
function aiRegroup(id) {
	var c = aiClientById(id);
	if (!c)
		return;
	aiReadGroups().then(function() {
		var groups = aiGroupsField(c.groups || [], aiLevelOf(c.scopes));
		var note = aiSheetNote();
		var busy = false;
		webuiSheet({
			title: webuiL('ai.groups_title', 'Tool groups of %s').replace('%s', function() { return c.name; }),
			body: [webuiEl('div', {className: 'webui-ai-form'}, groups.node),
				webuiEl('p', {className: 'webui-text-muted'}, webuiL('ai.groups_when', 'In effect from the connection\'s next request on, with the token it has.')),
				note],
			actions: [
				{label: webuiL('msg.cancel', 'Cancel'), value: 'cancel'},
				{label: webuiL('ai.save', 'Save'), primary: true, keepOpen: true, onClick: async function(sheet) {
					if (busy)
						return;
					busy = true;
					aiSay(note, null);
					var keys = groups.keys();
					var before = c.groups || [];
					var narrows = before.some(function(k) { return keys.indexOf(k) < 0; });
					var adds = keys.some(function(k) { return before.indexOf(k) < 0; });
					try {
						var now = await webuiV1('PATCH', '/ai/clients/' + encodeURIComponent(c.id), {body: {groups: keys.join(' ')}});
						busy = false;
						sheet.close('saved');
						aiWritten('clients');
						if (now && now.id) {
							// newer than any read of the list still on its way, which is not drawn over it
							++aiClientsRead;
							aiClients = (aiClients || []).map(function(x) { return x.id === now.id ? now : x; });
						}
						aiShowClients();
						aiFocusRow(c.id);
						webuiShowToast(webuiL('ai.groups_saved', 'Groups of %s saved').replace('%s', function() { return c.name; }));
					} catch (e) {
						busy = false;
						if (e.cancelled)
							return;
						if ((aiStillInEffect(e) && narrows) || e.code === 'no-such-name') {
							sheet.close('refused');
							aiSay(document.getElementById('aiClientsSaid'), aiWords(e, narrows ? 'narrow' : null, adds));
							await aiReadClients(true);
							aiFocusAfter();
							return;
						}
						aiSay(note, aiWords(e));
					}
				}}
			]
		});
	}, function(e) {
		webuiToastError(webuiL('ai.groups_btn', 'Groups'), e);
	});
}

/* Revoking, after a question: the token stops counting before the box writes
   the file, so a refusal of the write leaves it revoked all the same, and the
   page says so instead of the question. */
function aiRevoke(id) {
	var c = aiClientById(id);
	if (!c)
		return;
	webuiShowConfirm(webuiL('ai.revoke_title', 'Revoke the token?'),
		webuiLH('ai.revoke_ask', '%s loses its access at once: from its next request on the box turns its token down. To connect again it needs a new token.')
			.replace('%s', function() { return '<strong>' + escapeHtml(c.name) + '</strong>'; }),
		webuiL('ai.revoke', 'Revoke'), async function() {
			try {
				await webuiV1('DELETE', '/ai/clients/' + encodeURIComponent(c.id));
			} catch (e) {
				if (e.cancelled)
					throw e;
				if (aiStillInEffect(e) || e.code === 'no-such-name') {
					// the token counts no longer, or the connection was gone: its row goes at once
					aiClients = (aiClients || []).filter(function(x) { return x.id !== c.id; });
					aiShowClients();
					aiSay(document.getElementById('aiClientsSaid'), aiWords(e, e.code === 'no-such-name' ? null : 'revoke'));
					setTimeout(aiFocusAfter, 0);
					aiReadClients(true);
					return;
				}
				var words = aiWords(e);
				throw new Error(words.text + (words.detail ? ' ' + webuiL('ai.box_says', 'The box says: %s').replace('%s', function() { return words.detail; }) : ''));
			}
			aiWritten('clients');
			aiClients = (aiClients || []).filter(function(x) { return x.id !== c.id; });
			aiShowClients();
			webuiShowToast(webuiL('ai.revoked', 'Token of %s revoked').replace('%s', function() { return c.name; }));
			setTimeout(aiFocusAfter, 0);
			aiReadClients(true);
		});
}

// ---- the page ---------------------------------------------------------------

// What the page shows, read anew: quietly, so a read in the background asks for no sign-in
async function aiReread() {
	if (!aiSettings)
		return false;
	var got = await Promise.all([aiReadSettings(true), aiReadClients(true)]);
	return got[0] && got[1];
}

async function aiStart() {
	document.getElementById('aiAccessState').replaceChildren(webuiState('loading', webuiL('ai.reading', 'Reading the access'), ''));
	if (!(await aiReadSettings(false)))
		return;
	// the connections once the access could be read: a box without it or a
	// sign-in declined says so once, in the card above
	document.getElementById('aiClientsCard').hidden = false;
	document.getElementById('aiNew').hidden = false;
	if (aiClients === null)
		document.getElementById('aiClientsState').replaceChildren(webuiState('loading', webuiL('ai.reading_clients', 'Reading the connections'), ''));
	await aiReadClients(false);
}

webuiAfterTexts(function() {
	document.getElementById('aiEnabled').addEventListener('change', aiSwitch);
	document.getElementById('aiNew').addEventListener('click', aiNew);
	aiStart();
	// last used changes with every client's call: read again when the page
	// comes back into view, and every minute while it is shown
	webuiFollow({reread: aiReread, first: false, every: 60000});
});
