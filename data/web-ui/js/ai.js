// ai.js - the script of ai.html: the access AI clients in the home network
// have to the box at /mcp, the connections that hold a token for it, and the
// allowlists of the plugins they may start and the settings sections they may
// write in
//
// Copyright (C) 2026 Thilo Graf
// License: GPL-2.0-or-later
//
// Every route it uses needs the system level (GET and PUT /api/v1/ai/settings,
// GET /api/v1/ai/groups, GET, POST, PATCH and DELETE /api/v1/ai/clients, GET
// and PUT /api/v1/ai/allowlists, DELETE /api/v1/ai/allowlists/{kind}/{name}),
// so its first read asks for a sign-in where the box refuses it. A token is in
// the answer that makes it and in no other: the page shows it in one dialog and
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
	settings: ['ai.group_settings', 'Settings', 'ai.group_settings_what', 'Changes settings in the sections ticked under Allowlists on this page, and in them only the settings listed there'],
	plugins: ['ai.group_plugins', 'Plugins', 'ai.group_plugins_what', 'Starts the plugins ticked under Allowlists on this page'],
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

/* Own words for the refusals of the allowlist routes, keyed as AI_REFUSALS
   is; the box's own reason follows them (aiListWords). There no-such-name
   and bad-string mean other things than for a connection: a plugin no longer
   on the box, where a save names one, and an entry the list cannot take. A
   removal the box answers no-such-name for found its entry out already,
   which is no refusal (aiListsRemove). */
var AI_LIST_REFUSALS = {
	'allowlists-changed': ['ai.lists_err_changed', 'Somebody else changed the lists meanwhile, so your ticks were not saved. The lists are shown as they are now: look at them and save again.'],
	'settings-section-denied': ['ai.lists_err_denied', 'One of the sections ticked is never open to AI clients.'],
	'bad-string': ['ai.lists_err_entry', 'The box cannot take one of the plugins ticked into the list.'],
	'no-such-name': ['ai.lists_err_gone', 'An entry ticked is no longer on the box. The lists are shown as they are now.'],
	'plugin-list-unavailable': ['ai.lists_err_plugins', 'The box could not read its plugins.'],
	'webserver-not-configured.409': ['ai.err_restoring', 'Settings put back from a backup are waiting for the restart that reads them, and the box writes nothing until then.'],
	'webserver-not-configured.500': ['ai.err_unwritten', 'The box could not write its access file.']
};

/* What stays in effect where a change of the lists that takes something away
   could not be written to the access file, as AI_ANYWAY says it for the
   connections: a change of both lists (change), or one entry taken out
   (remove). Then what puts it into the file. */
var AI_LIST_ANYWAY = {
	change: ['ai.lists_err_change_anyway', 'What the change takes away no longer counts all the same, and a restart of the box or of its web server would give it back where the access file still names it.',
		'ai.lists_err_save_again', 'Your ticks are kept: save again once the box can.'],
	remove: ['ai.lists_err_remove_anyway', 'The entry no longer counts all the same, and a restart of the box or of its web server would give it back where the access file still names it.',
		'ai.lists_err_next', 'The next change to the lists that the box can write puts this into the file as well.']
};

/* Why a section is never open to AI clients, in the page's words: by the
   section's name, and by what the box says for every section holding a
   credential. Any other reason is told in the box's words (never). */
var AI_NEVER = {
	network: ['ai.lists_never_network', 'Never open to AI clients: the section holds the network settings, through which the box can be cut off from the network.'],
	parental: ['ai.lists_never_parental', 'Never open to AI clients: the section holds the parental lock and its PIN.'],
	update: ['ai.lists_never_update', 'Never open to AI clients: the section decides where the box fetches its software from.'],
	misc: ['ai.lists_never_misc', 'Never open to AI clients: the section holds the keys of online services, chooses the program a key starts and how plugins are offered, and names the folders the box reads plugins and the guide from.'],
	weather: ['ai.lists_never_weather', 'Never open to AI clients: the section holds the key of the weather service.']
};
var AI_NEVER_CREDENTIAL = ['holds a credential', 'ai.lists_never_credential', 'Never open to AI clients: the section holds a credential.'];

/* What stands in place of the box of an entry that can never be ticked: a
   lock, beside a mark at its name. The box stays, disabled and out of sight,
   for assistive technology; dimming alone is too faint to tell it apart. */
var AI_LOCK_SVG = '<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><rect x="5" y="11" width="14" height="10" rx="2"/><path d="M8 11V7a4 4 0 0 1 8 0v4"/></svg>';

function aiListsLock() {
	return webuiEl('span', {className: 'webui-ai-allow-lock', attrs: {'aria-hidden': 'true'}}, webuiMarkup(AI_LOCK_SVG));
}

var AI_REVOKE_SVG = '<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" aria-hidden="true" focusable="false"><circle cx="12" cy="12" r="9"/><path d="M5.6 5.6l12.8 12.8"/></svg>';

var aiSettings = null;	// the settings in effect, as last read or written
var aiGroups = null;	// the groups the box offers, once read
var aiClients = null;	// the connections as last read: never a token
var aiClientsRead = 0;	// counts the reads of the list, so only the newest is drawn
var aiSwitching = false;	// a write of the switch is under way
var aiLists = null;	// the allowlists as last answered: what is in effect, its revision, whether the file holds it
var aiListsChoice = Object.create(null);	// ticks changed and not saved yet, by entry: ticked or not
var aiListsOpen = Object.create(null);	// the sections whose writable settings are shown, by name
var aiListsRead = 0;	// counts the reads of the lists, so only the newest is drawn
var aiListsBusy = false;	// a write of the lists is under way
var aiListsStale = false;	// the box changed the lists without answering them: read again before a write
var aiListsAbsent = false;	// the box keeps no allowlists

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

// ---- the allowlists ---------------------------------------------------------

// An entry of a list by its key: the list and the name in it
function aiListKey(kind, name) {
	return kind + ':' + name;
}

// The entries the lists name in an answer of the box, by their keys
function aiListsAllowed(d) {
	var out = [];
	(d.plugins || []).forEach(function(p) { if (p.allowed) out.push(aiListKey('plugins', p.id)); });
	(d.sections || []).forEach(function(x) { if (x.allowed) out.push(aiListKey('sections', x.name)); });
	return out;
}

// The entries of an answer that can be ticked, by their keys: whether the lists name them
function aiListsTickable(d) {
	var out = Object.create(null);
	(d.plugins || []).forEach(function(p) {
		if (p.installed !== false && !p.never)
			out[aiListKey('plugins', p.id)] = !!p.allowed;
	});
	(d.sections || []).forEach(function(x) {
		if (!x.never && (x.writable || []).length)
			out[aiListKey('sections', x.name)] = !!x.allowed;
	});
	return out;
}

/* Whether entries differ between two answers of the box, other than those the
   page's own change moved (own: their keys): named or not, on the box or not,
   open to AI clients or never */
function aiListsMoved(a, b, own) {
	var marks = function(d) {
		var out = Object.create(null);
		(d.plugins || []).forEach(function(p) {
			out[aiListKey('plugins', p.id)] = (p.allowed ? 'a' : '-') + (p.installed === false ? 'g' : '-') + (p.never ? 'n' : '-');
		});
		(d.sections || []).forEach(function(x) {
			out[aiListKey('sections', x.name)] = (x.allowed ? 'a' : '-') + (x.never ? 'n' : '-');
		});
		return out;
	};
	var was = marks(a);
	var now = marks(b);
	return Object.keys(was).concat(Object.keys(now)).some(function(k) {
		return own.indexOf(k) < 0 && was[k] !== now[k];
	});
}

// What a section is called: the page's name for it, else the box menu's heading, else its name
function aiSectionTitle(x) {
	return webuiL('set.sec_' + x.name, x.label || x.name);
}

// Words as one line, the box's reason after them
function aiWordsLine(words) {
	return words.detail ? words.text + ' ' + webuiL('ai.box_says', 'The box says: %s').replace('%s', function() { return words.detail; })
		: words.text;
}

// Why a section is never open to AI clients: in the page's words where it has them, else the box's reason
function aiNeverWords(x) {
	if (Object.prototype.hasOwnProperty.call(AI_NEVER, x.name))
		return {text: webuiL(AI_NEVER[x.name][0], AI_NEVER[x.name][1]), detail: ''};
	if (x.never === AI_NEVER_CREDENTIAL[0])
		return {text: webuiL(AI_NEVER_CREDENTIAL[1], AI_NEVER_CREDENTIAL[2]), detail: ''};
	return {text: webuiL('ai.lists_never', 'Never open to AI clients.'), detail: x.never};
}

/* A refusal of the allowlist routes in words, as aiWords tells one of the
   connections: the card's own words (AI_LIST_REFUSALS); for a change or a
   removal the box could not write, what is out of effect all the same
   (anyway: change, remove), whether nothing was added (added) and what to do.
   The box's reason follows where it says more. A refusal allowlists-changed
   is told by aiListsChangedWords, once the lists are read again; one for want
   of the plugin list reaches this only where a save adds a plugin, which then
   changed nothing. */
function aiListWords(e, anyway, added) {
	if (!e || e.cancelled || !e.status)
		return {text: webuiErrText(e), detail: ''};
	var own = AI_LIST_REFUSALS[e.code + '.' + e.status] || AI_LIST_REFUSALS[e.code];
	var text = own ? webuiL(own[0], own[1]) : webuiErrText(e);
	if (e.code === 'webserver-not-configured') {
		var still = anyway && AI_LIST_ANYWAY[anyway];
		if (still)
			text += ' ' + webuiL(still[0], still[1]);
		if (still && added)
			text += ' ' + webuiL('ai.lists_err_none_added', 'Nothing was added.');
		if (!still)
			text += ' ' + webuiL('ai.err_nothing', 'Nothing was changed.');
		text += ' ' + (e.status === 409 ? webuiL('ai.err_after_restart', 'Make the change again after the restart.')
			: still ? webuiL(still[2], still[3]) : webuiL('ai.err_try_again', 'Try again in a moment.'));
	} else if (e.code === 'plugin-list-unavailable') {
		text += ' ' + webuiL('ai.err_nothing', 'Nothing was changed.');
	}
	return {text: text, detail: e.message && e.message !== text ? e.message : ''};
}

/* Whether a 409 allowlists-changed came from the access file rather than
   from lists that moved since they were read: the lists read again (read:
   whether they were) say the file does not hold them (saved false) and
   either stand at the revision sent, the change having taken nothing away,
   or moved only where the page's own change took something away (taken: the
   keys). saved false alone does not tell it, as a write that failed or
   could not read the file leaves it so as well. before: the lists the
   request was made from. */
function aiListsFileCase(before, taken, read) {
	return !!read && aiLists !== before && aiLists.saved === false
		&& (aiLists.revision === before.revision || !aiListsMoved(before, aiLists, taken));
}

/* A save or a write of the lists as they stand (rewrite) the box answered 409
   allowlists-changed, in words once the lists are read again. From the
   access file (file, aiListsFileCase): the file is not what the box last
   read or wrote, and the box writes nothing over it until a restart reads
   it in, so no word of saving again, the box's reason after the words. Else
   somebody else changed them since they were read, which needs no reason, as
   the card shows them anew. */
function aiListsChangedWords(e, rewrite, file) {
	if (file)
		return {text: webuiL('ai.lists_err_file', 'Not saved: the access file of the box does not hold the allowlists as the box last read or wrote them, for instance after a change by hand, so the box writes nothing over it. A restart of the box or of its web server reads the file in, and from then on the lists are what the file says.'),
			detail: e.message || ''};
	if (rewrite)
		return {text: webuiL('ai.lists_err_changed_meanwhile', 'Somebody else changed the lists meanwhile; they are shown as they are now.'), detail: ''};
	return {text: webuiL(AI_LIST_REFUSALS['allowlists-changed'][0], AI_LIST_REFUSALS['allowlists-changed'][1]), detail: ''};
}

// That the lists moved while ticks wait, in words
function aiListsMovedText() {
	return webuiL('ai.lists_moved', 'The lists changed meanwhile; your ticks are kept: look at them before saving.');
}

// Words in the note of the lists, brought into view: the press that led to them may be far from it
function aiListsSay(words) {
	var note = document.getElementById('aiListsSaid');
	aiSay(note, words);
	if (words)
		note.scrollIntoView({block: 'nearest'});
}

// Whether an entry is ticked: as chosen and not saved yet, else as the box has it
function aiListsTicked(key, allowed) {
	return key in aiListsChoice ? aiListsChoice[key] : !!allowed;
}

// Says beside Save whether ticks wait to be saved
function aiListsShowPending() {
	document.getElementById('aiListsPending').textContent =
		Object.keys(aiListsChoice).length ? webuiL('ai.lists_pending', 'Not saved yet') : '';
}

// Forgets the ticks not saved yet that are what the box has, or whose entry can no longer be ticked
function aiListsPrune() {
	var has = aiLists ? aiListsTickable(aiLists) : Object.create(null);
	Object.keys(aiListsChoice).forEach(function(k) {
		if (!(k in has) || has[k] === aiListsChoice[k])
			delete aiListsChoice[k];
	});
	aiListsShowPending();
}

/* A tick changed: kept as chosen until it is saved. While a write is under
   way it is kept whatever it is, as the answer may change what the box has;
   the answer then forgets it where it is what the box has (aiListsPrune). */
function aiListsTick(key, box) {
	aiListsChoice[key] = box.checked;
	if (aiListsBusy)
		aiListsShowPending();
	else
		aiListsPrune();
}

/* A write of the lists begins or ends: every button that writes them (Save,
   Write it again, each Remove) says meanwhile that it is unavailable, and a
   press on one does nothing */
function aiListsBusyMark(on) {
	aiListsBusy = on;
	document.querySelectorAll('#aiListsSave, #aiListsWrite, .webui-ai-allow [data-act="remove"]').forEach(function(b) {
		if (on)
			b.setAttribute('aria-disabled', 'true');
		else
			b.removeAttribute('aria-disabled');
	});
}

// The button that takes an entry out of its list at once, described by what is said of the entry where given
function aiListsRemoveButton(kind, name, title, described) {
	var attrs = {'aria-label': webuiL('ai.lists_remove_of', 'Remove %s').replace('%s', function() { return title; }), 'data-act': 'remove'};
	if (described)
		attrs['aria-describedby'] = described;
	if (aiListsBusy)
		attrs['aria-disabled'] = 'true';
	return webuiEl('div', {className: 'webui-ai-allow-act'},
		webuiEl('button', {type: 'button', className: 'webui-btn', attrs: attrs,
			on: {click: function() { aiListsRemove(kind, name, title); }}},
			webuiL('ai.lists_remove', 'Remove')));
}

/* One plugin: its box to tick, its title and id, marked where the box keeps
   it out of its own menus. One whose id the list cannot take shows a lock
   and a mark with the reason; one the list still names but the box no
   longer has has nothing to tick, and its Remove is described by why.
   Remove where the list names it. */
function aiPluginRow(p, i) {
	var id = 'ai-lp-' + i;
	var key = aiListKey('plugins', p.id);
	var gone = p.installed === false;
	var never = !gone && !!p.never;
	var title = p.title || p.id;
	var said = [];
	if (title !== p.id)
		said.push(webuiEl('small', {id: id + '-id', className: 'webui-ai-allow-id'}, p.id));
	if (gone)
		said.push(webuiEl('small', {id: id + '-why'}, webuiL('ai.lists_gone_text',
			'Still in the list, but this box no longer has it: it starts nothing until it is back, and stays in the list until you remove it.')));
	else if (never)
		said.push(webuiEl('small', {id: id + '-why'}, aiWordsLine({text: webuiL('ai.lists_plugin_never',
			'Its id cannot stand in the list, so AI clients never start it.'), detail: p.never})));
	else if (p.hidden)
		said.push(webuiEl('small', {id: id + '-why'}, webuiL('ai.lists_hidden_text',
			'Kept out of the box\'s menus. Ticked, AI clients can start it all the same.')));
	var described = said.map(function(s) { return s.id; }).join(' ');
	var mark = gone ? webuiEl('span', {className: 'webui-pill warn'}, webuiL('ai.lists_gone', 'Not on this box'))
		: never ? webuiEl('span', {className: 'webui-pill'}, webuiL('ai.lists_never_mark', 'Never open'))
		: p.hidden ? webuiEl('span', {className: 'webui-pill'}, webuiL('ai.lists_hidden', 'Hidden')) : null;
	var tick = gone ? webuiEl('span', {})
		: webuiEl('input', {type: 'checkbox', id: id, value: p.id, disabled: never, checked: !never && aiListsTicked(key, p.allowed),
			className: never ? 'webui-visually-hidden' : '',
			attrs: described ? {'data-act': 'tick', 'aria-describedby': described} : {'data-act': 'tick'},
			on: {change: function(ev) { aiListsTick(key, ev.currentTarget); }}});
	return webuiEl('li', {className: gone ? 'is-gone' : never ? 'is-never' : '', data: {key: key}},
		tick,
		never ? aiListsLock() : null,
		webuiEl('div', {className: 'webui-ai-allow-main'},
			webuiEl('div', {className: 'webui-ai-allow-name'}, gone ? webuiEl('span', {}, title) : webuiEl('label', {htmlFor: id}, title), mark),
			said),
		p.allowed ? aiListsRemoveButton('plugins', p.id, title, gone ? id + '-why' : '') : null);
}

/* One section: its box to tick, its name and, folded, the settings an AI
   client may write in it once it is ticked, by label, else by key; a label
   the section gives twice names the key as well, so that the two stay apart.
   One never open, or with nothing in it an AI client could write, shows a
   lock and a mark with the reason. Remove where the list names it. */
function aiSectionRow(x, i) {
	var id = 'ai-ls-' + i;
	var key = aiListKey('sections', x.name);
	var never = !!x.never;
	var title = aiSectionTitle(x);
	var rows = never ? [] : x.writable || [];
	// nothing in it AI clients could write: shut as one never open
	var shut = never || !rows.length;
	var said = [webuiEl('small', {id: id + '-id', className: 'webui-ai-allow-id'}, x.name)];
	if (never)
		said.push(webuiEl('small', {id: id + '-why'}, aiWordsLine(aiNeverWords(x))));
	else if (!rows.length)
		said.push(webuiEl('small', {id: id + '-why'}, webuiL('ai.lists_writable_none', 'None of its settings is open to AI clients.')));
	var labels = Object.create(null);
	rows.forEach(function(r) {
		if (r.label)
			labels[r.label] = (labels[r.label] || 0) + 1;
	});
	var fold = !rows.length ? null : webuiEl('details', {className: 'webui-ai-writable', attrs: aiListsOpen[x.name] ? {open: ''} : {},
		on: {toggle: function(ev) { aiListsOpen[x.name] = ev.currentTarget.open; }}},
		webuiEl('summary', {attrs: {'data-act': 'rows'}},
			webuiEl('span', {className: 'webui-visually-hidden'}, title + ': '),
			rows.length === 1 ? webuiL('ai.lists_writable_one', '1 setting AI clients may write')
				: webuiL('ai.lists_writable', '%n settings AI clients may write').replace('%n', function() { return webuiNumber(rows.length); })),
		webuiEl('ul', {}, rows.map(function(r) {
			return webuiEl('li', {}, !r.label ? r.key : labels[r.label] > 1 ? r.label + ' (' + r.key + ')' : r.label);
		})));
	// the folded settings below the rest, so that Remove stays beside the name when they are open
	var mark = !shut ? null : webuiEl('span', {className: 'webui-pill'},
		never ? webuiL('ai.lists_never_mark', 'Never open') : webuiL('ai.lists_empty_mark', 'Nothing to open'));
	return webuiEl('li', {className: never ? 'is-never' : shut ? 'is-empty' : '', data: {key: key}},
		webuiEl('input', {type: 'checkbox', id: id, value: x.name, disabled: shut, checked: !shut && aiListsTicked(key, x.allowed),
			className: shut ? 'webui-visually-hidden' : '',
			attrs: {'data-act': 'tick', 'aria-describedby': said.map(function(s) { return s.id; }).join(' ')},
			on: {change: function(ev) { aiListsTick(key, ev.currentTarget); }}}),
		shut ? aiListsLock() : null,
		webuiEl('div', {className: 'webui-ai-allow-main'},
			webuiEl('div', {className: 'webui-ai-allow-name'}, webuiEl('label', {htmlFor: id}, title), mark),
			said),
		x.allowed ? aiListsRemoveButton('sections', x.name, title, '') : null,
		fold);
}

// Where the focus is among the entries: their list, the entry's key and place, and which of its controls
function aiListsFocusAt() {
	var a = document.activeElement;
	var li = a && a.closest ? a.closest('.webui-ai-allow > li[data-key]') : null;
	return !li ? null : {list: li.parentNode.id, key: li.dataset.key, act: a.getAttribute('data-act') || '',
		place: Array.prototype.indexOf.call(li.parentNode.children, li)};
}

/* The focus back where aiListsFocusAt found it, once the entries are drawn
   anew: on the same control of the same entry, else on another of its
   controls (its box to tick, once Remove took it out), else on the entry now
   at its place, else on Save */
function aiListsRefocus(at) {
	if (!at)
		return;
	var rows = Array.prototype.slice.call(document.getElementById(at.list).children);
	var li = rows.filter(function(r) { return r.dataset.key === at.key; })[0] || rows[Math.min(at.place, rows.length - 1)];
	var to = li ? li.querySelector('[data-act="' + at.act + '"]:not([disabled])') || li.querySelector('[data-act]:not([disabled])') : null;
	(to || document.getElementById('aiListsSave')).focus();
}

/* Draws the lists as aiLists has them, the ticks not saved yet laid over them
   (aiListsPrune forgets those that are what the box has); the sections
   unfolded stay so, and so does the focus. While the access file does not
   hold the lists in effect (saved false), the card says so and offers to
   write them again. */
function aiShowLists() {
	var d = aiLists;
	var at = aiListsFocusAt();
	aiListsPrune();
	var plugins = document.getElementById('aiListsPlugins');
	var rows = (d.plugins || []).map(aiPluginRow);
	plugins.replaceChildren.apply(plugins, rows.length ? rows
		: [webuiEl('li', {className: 'webui-ai-allow-empty'}, webuiL('ai.lists_no_plugins', 'This box has no plugins.'))]);
	var sections = document.getElementById('aiListsSections');
	sections.replaceChildren.apply(sections, (d.sections || []).map(aiSectionRow));
	document.getElementById('aiListsUnsaved').hidden = d.saved !== false;
	document.getElementById('aiListsState').replaceChildren();
	document.getElementById('aiLists').hidden = false;
	aiListsRefocus(at);
}

/* An answer of the box with the lists, drawn with the ticks not saved yet laid
   over it, and newer than any read of them still on its way. Answers whether,
   with ticks still waiting, it moved entries the page's own change did not
   (own: the keys that change moved), which the caller then says. */
function aiListsAdopt(d, own) {
	var before = aiLists;
	++aiListsRead;
	aiLists = d;
	aiListsStale = false;
	aiShowLists();
	return !!before && Object.keys(aiListsChoice).length > 0 && aiListsMoved(before, d, own || []);
}

/* Reads the lists: at load with a sign-in where the box asks for one, else
   quietly. Answers {ok, moved}: whether they were read, or left alone, and
   whether the answer moved entries while ticks wait (aiListsAdopt). A read in
   the background leaves a form with ticks not saved yet as it is, as Save
   finds out whether the lists moved meanwhile, unless the box changed them
   without answering them (aiListsStale); after a refusal (force) they are
   read and drawn whatever the form holds. Otherwise an answer that is the
   one shown changes nothing, and a read that fails after the lists were
   shown leaves them. */
async function aiListsLoad(quiet, force, own) {
	if (aiListsAbsent || (quiet && !force && (aiListsBusy || (!aiListsStale && Object.keys(aiListsChoice).length))))
		return {ok: true, moved: false};
	var n = ++aiListsRead;
	try {
		var d = quiet ? await _webuiV1Read('/ai/allowlists') : await webuiV1('GET', '/ai/allowlists');
		if (n !== aiListsRead)
			return {ok: true, moved: false};
		if (!d)
			return {ok: false, moved: false};
		// after a refusal the form may hold what the box no longer takes: drawn anew whatever the answer
		if (!force && aiLists && !aiListsStale && JSON.stringify(d) === JSON.stringify(aiLists))
			return {ok: true, moved: false};
		return {ok: true, moved: aiListsAdopt(d, own)};
	} catch (e) {
		if (n !== aiListsRead || quiet || aiLists !== null)
			return {ok: false, moved: false};
		var state = document.getElementById('aiListsState');
		var title = webuiL('ai.lists_unread', 'The allowlists could not be read');
		var retry = function() { aiReadLists(); };
		if (e.status === 404) {
			// a box whose software keeps no allowlists: nothing to read later either
			aiListsAbsent = true;
			state.replaceChildren(webuiState('empty', webuiL('ai.lists_absent', 'No allowlists on this box'),
				webuiL('ai.lists_absent_text', 'The software of this box does not keep them yet.')));
			return {ok: true, moved: false};
		}
		state.replaceChildren(e.code === 'plugin-list-unavailable'
			? webuiState('error', title, webuiL('ai.lists_err_plugins', 'The box could not read its plugins.'), {retry: retry})
			: webuiStateFor(e, {retry: retry, title: title}));
		return {ok: false, moved: false};
	}
}

// The lists read at load or in the background, saying where they moved while ticks wait; resolves whether they were read
async function aiReadLists(quiet) {
	var got = await aiListsLoad(quiet, false);
	if (got.moved)
		aiListsSay({text: aiListsMovedText(), detail: ''});
	return got.ok;
}

// The lists read again a little later, after the box changed them without answering them
function aiListsReadSoon() {
	setTimeout(async function() {
		if (!aiListsStale || aiListsBusy)
			return;
		var got = await aiListsLoad(true, true);
		if (got.moved)
			aiListsSay({text: aiListsMovedText(), detail: ''});
	}, 5000);
}

/* Before a write: lists the box changed without answering them are read
   first, so the write goes out at the revision they stand at. Answers whether
   it may go on: not where they cannot be read, nor where entries moved
   meanwhile while ticks wait, which the card then says, so the user looks
   before saving. */
async function aiListsFresh() {
	if (!aiListsStale)
		return true;
	var got = await aiListsLoad(true, true);
	if (!got.ok) {
		aiListsSay({text: webuiL('ai.lists_stale_unread', 'The lists could not be read again, so nothing was written: try again in a moment.'), detail: ''});
		return false;
	}
	if (got.moved) {
		aiListsSay({text: aiListsMovedText(), detail: ''});
		return false;
	}
	return true;
}

/* Lists the box changed and wrote but could not answer, as it could not read
   its plugins: shown as they now are, named(kind, name) saying per entry
   whether the lists name it, the file holding them; read again before the
   next write and a little later */
function aiListsTookUnanswered(named) {
	++aiListsRead;
	aiLists.plugins = (aiLists.plugins || []).filter(function(p) { return p.installed !== false || named('plugins', p.id); });
	aiLists.plugins.forEach(function(p) { p.allowed = named('plugins', p.id); });
	(aiLists.sections || []).forEach(function(x) { x.allowed = named('sections', x.name); });
	aiLists.saved = true;
	aiListsStale = true;
	aiShowLists();
	aiListsReadSoon();
}

/* Saves both lists as ticked, with the revision they were read at, so a form
   read before somebody else's change cannot undo it: the box then answers 409
   allowlists-changed, and the card shows the lists as they are now, the ticks
   dropped (aiListsChangedWords). A plugin the lists name that is no longer on
   the box cannot be ticked and is sent as it is, so that only its Remove takes
   it out. What a change takes away is out of effect before the box writes its
   file: where the file could not be written, an entry is no longer there or
   the box takes it no longer, the card shows the lists as they are now, the
   ticks kept. A save that adds no plugin is written before the box reads its
   plugins, so one the box answers without them went through. One write of the
   lists at a time. */
async function aiSaveLists() {
	if (aiListsBusy || !aiLists)
		return;
	aiListsBusyMark(true);
	try {
		if (!(await aiListsFresh()))
			return;
		var ticked = function(list) {
			return Array.prototype.filter.call(document.querySelectorAll('#' + list + ' input[type="checkbox"]'), function(b) {
				return b.checked && !b.disabled;
			}).map(function(b) { return b.value; });
		};
		var listed = (aiLists.plugins || []).filter(function(p) { return p.allowed; });
		var plugins = ticked('aiListsPlugins').concat(listed.filter(function(p) { return p.installed === false; })
			.map(function(p) { return p.id; }));
		var addsPlugin = plugins.some(function(id) { return !listed.some(function(p) { return p.id === id; }); });
		// a section with nothing to write that the list names stays until it is removed
		var sections = ticked('aiListsSections').concat((aiLists.sections || []).filter(function(x) {
			return x.allowed && !x.never && !(x.writable || []).length;
		}).map(function(x) { return x.name; }));
		var was = aiListsAllowed(aiLists);
		var will = plugins.map(function(p) { return aiListKey('plugins', p); })
			.concat(sections.map(function(s) { return aiListKey('sections', s); }));
		var taken = was.filter(function(k) { return will.indexOf(k) < 0; });
		var adds = will.some(function(k) { return was.indexOf(k) < 0; });
		var before = aiLists;
		try {
			var d = await webuiV1('PUT', '/ai/allowlists', {body: {revision: before.revision, plugins: plugins.join(' '), sections: sections.join(' ')}});
			// the ticks it carried are what the box has now and drop out as it is drawn; one changed meanwhile stays
			aiListsSay(null);
			aiListsAdopt(d);
			webuiShowToast(webuiL('ai.lists_saved', 'Allowlists saved'));
		} catch (e) {
			if (e.cancelled)
				return;
			if (e.code === 'plugin-list-unavailable' && !addsPlugin) {
				aiListsTookUnanswered(function(kind, name) { return (kind === 'plugins' ? plugins : sections).indexOf(name) >= 0; });
				aiListsSay({text: webuiL('ai.lists_saved_unread', 'Saved. The box could not read its plugins to show the lists anew: the page reads them again in a moment.'),
					detail: e.message || ''});
				return;
			}
			if (e.code === 'allowlists-changed') {
				// the ticks go at once, also where the lists cannot be read again
				aiListsChoice = Object.create(null);
				aiShowLists();
			}
			var again = {ok: false, moved: false};
			if (e.code === 'allowlists-changed' || e.code === 'no-such-name' || e.code === 'settings-section-denied'
				|| e.code === 'bad-string' || aiStillInEffect(e))
				again = await aiListsLoad(true, true, taken);
			var moved = again.moved;
			var words = e.code === 'allowlists-changed' ? aiListsChangedWords(e, false, aiListsFileCase(before, taken, again.ok))
				: aiListWords(e, taken.length ? 'change' : null, adds);
			if (moved)
				words.text += ' ' + aiListsMovedText();
			aiListsSay(words);
		}
	} finally {
		aiListsBusyMark(false);
		aiListsPrune();
	}
}

/* Writes the lists as they stand where the access file does not hold them
   (saved false), exactly as the card read them, plugins no longer on the box
   included, with the revision they were read at, so that the file holds again
   what is in effect. It adds no plugin, so the box writes it before it reads
   its plugins, and one it answers without them went through. Where the box
   refuses, the card says why. The ticks not saved yet stay as they are. */
async function aiListsWriteAgain() {
	if (aiListsBusy || !aiLists)
		return;
	aiListsBusyMark(true);
	try {
		if (!(await aiListsFresh()))
			return;
		var plugins = (aiLists.plugins || []).filter(function(p) { return p.allowed; }).map(function(p) { return p.id; });
		var sections = (aiLists.sections || []).filter(function(x) { return x.allowed; }).map(function(x) { return x.name; });
		var before = aiLists;
		try {
			var d = await webuiV1('PUT', '/ai/allowlists', {body: {revision: before.revision, plugins: plugins.join(' '), sections: sections.join(' ')}});
			aiListsSay(null);
			aiListsAdopt(d);
			webuiShowToast(webuiL('ai.lists_written', 'The allowlists are in the access file now'));
		} catch (e) {
			if (e.cancelled)
				return;
			if (e.code === 'plugin-list-unavailable') {
				aiListsTookUnanswered(function(kind, name) { return (kind === 'plugins' ? plugins : sections).indexOf(name) >= 0; });
				aiListsSay({text: webuiL('ai.lists_saved_unread', 'Saved. The box could not read its plugins to show the lists anew: the page reads them again in a moment.'),
					detail: e.message || ''});
				return;
			}
			var again = {ok: false, moved: false};
			if (e.code === 'allowlists-changed' || e.code === 'no-such-name' || aiStillInEffect(e))
				again = await aiListsLoad(true, true);
			var moved = again.moved;
			var words = e.code === 'allowlists-changed' ? aiListsChangedWords(e, true, aiListsFileCase(before, [], again.ok)) : aiListWords(e);
			if (moved)
				words.text += ' ' + aiListsMovedText();
			aiListsSay(words);
		}
	} finally {
		aiListsBusyMark(false);
		aiListsPrune();
	}
}

/* Takes one entry out of its list through the route that needs no revision,
   so a revocation goes through whatever changed the lists meanwhile; the
   ticks not saved yet stay, and where other entries moved meanwhile, the card
   says so. The entry is out of effect before the box writes its file, so
   where the file could not be written, the card says that it is out all the
   same. Where the box took it out but could not read its plugins to answer
   the lists, the card shows it out and reads the lists again before the next
   write and a little later. An entry the box finds out already is no refusal:
   the card says so in passing and shows the lists as they are now. A removal
   carries no revision, so 409 allowlists-changed means the access file is not
   what the box last read or wrote: the entry is out all the same, and the box
   writes nothing over the file until a restart reads it in. */
async function aiListsRemove(kind, name, title) {
	if (aiListsBusy)
		return;
	aiListsBusyMark(true);
	var key = aiListKey(kind, name);
	try {
		var d = await webuiV1('DELETE', '/ai/allowlists/' + kind + '/' + encodeURIComponent(name));
		var moved = aiListsAdopt(d, [key]);
		aiListsSay(moved ? {text: aiListsMovedText(), detail: ''} : null);
		webuiShowToast(webuiL('ai.lists_removed', '%s taken out of the list').replace('%s', function() { return title; }));
	} catch (e) {
		if (e.cancelled)
			return;
		if (e.code === 'plugin-list-unavailable') {
			var listed = aiListsAllowed(aiLists);
			aiListsTookUnanswered(function(k, n) {
				var at = aiListKey(k, n);
				return at !== key && listed.indexOf(at) >= 0;
			});
			aiListsSay({text: webuiL('ai.lists_out_unread', '%s is out of the list. The box could not read its plugins to show the lists anew: the page reads them again in a moment.')
				.replace('%s', function() { return title; }), detail: e.message || ''});
			return;
		}
		if (e.code === 'no-such-name') {
			var out = await aiListsLoad(true, true, [key]);
			webuiShowToast(webuiL('ai.lists_already_out', '%s was already out of the list').replace('%s', function() { return title; }), 'note');
			if (out.moved)
				aiListsSay({text: aiListsMovedText(), detail: ''});
			return;
		}
		if (e.code === 'allowlists-changed') {
			var file = await aiListsLoad(true, true, [key]);
			var told = {text: webuiL('ai.lists_err_file_remove', '%s is out all the same. The access file still holds the lists as they are there, and after a restart of the box or of its web server what the file says counts again.')
				.replace('%s', function() { return title; }), detail: e.message || ''};
			if (file.moved)
				told.text += ' ' + aiListsMovedText();
			aiListsSay(told);
			return;
		}
		var moved = aiStillInEffect(e) ? (await aiListsLoad(true, true, [key])).moved : false;
		var words = aiListWords(e, 'remove');
		if (moved)
			words.text += ' ' + aiListsMovedText();
		aiListsSay(words);
	} finally {
		aiListsBusyMark(false);
		aiListsPrune();
	}
}

// ---- the page ---------------------------------------------------------------

// What the page shows, read anew: quietly, so a read in the background asks for no sign-in
async function aiReread() {
	if (!aiSettings)
		return false;
	var got = await Promise.all([aiReadSettings(true), aiReadClients(true), aiReadLists(true)]);
	return got[0] && got[1] && got[2];
}

async function aiStart() {
	document.getElementById('aiAccessState').replaceChildren(webuiState('loading', webuiL('ai.reading', 'Reading the access'), ''));
	if (!(await aiReadSettings(false)))
		return;
	// the connections and the allowlists once the access could be read: a box
	// without it or a sign-in declined says so once, in the card above
	document.getElementById('aiClientsCard').hidden = false;
	document.getElementById('aiNew').hidden = false;
	document.getElementById('aiListsCard').hidden = false;
	if (aiClients === null)
		document.getElementById('aiClientsState').replaceChildren(webuiState('loading', webuiL('ai.reading_clients', 'Reading the connections'), ''));
	if (aiLists === null && !aiListsAbsent)
		document.getElementById('aiListsState').replaceChildren(webuiState('loading', webuiL('ai.reading_lists', 'Reading the allowlists'), ''));
	await Promise.all([aiReadClients(false), aiReadLists(false)]);
}

webuiAfterTexts(function() {
	document.getElementById('aiEnabled').addEventListener('change', aiSwitch);
	document.getElementById('aiNew').addEventListener('click', aiNew);
	document.getElementById('aiListsSave').addEventListener('click', aiSaveLists);
	document.getElementById('aiListsWrite').addEventListener('click', aiListsWriteAgain);
	aiStart();
	// last used changes with every client's call, and another page may change
	// the allowlists: read again when the page comes back into view, and every
	// minute while it is shown
	webuiFollow({reread: aiReread, first: false, every: 60000});
});
