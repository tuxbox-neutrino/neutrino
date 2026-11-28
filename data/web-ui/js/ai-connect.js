// ai-connect.js - the script of ai-connect.html: how an AI client in the
// home network is connected to the box
//
// Copyright (C) 2026 Thilo Graf
// License: GPL-2.0-or-later
//
// What it shows is GET /api/v1/ai/guides as the box answers it: the address
// of /mcp under the name and port the page reached the box by, BOX-ADDRESS
// where the box goes by no such name, and for each client what it is set up
// with, YOUR-TOKEN standing for its token. The page makes no address up and
// holds no token. GET /api/v1/ai/settings says why /mcp does not answer yet.
// Both need the system level, so the first read asks for a sign-in where the
// box refuses it.

// The clients the box writes guides for, by their ids: their names and the
// steps before what the guide gives them. A client the box names and this
// table does not know is shown by its id, with the general step.
var AI_CLIENTS = {
	'claude-code': {name: 'Claude Code', steps: [
		['ai.connect_cc_make', 'Make a connection for Claude Code under AI access and copy its token.'],
		['ai.connect_cc_run', 'On the computer Claude Code runs on, in the home network, run this command with the token in place of YOUR-TOKEN:']]},
	'home-assistant': {name: 'Home Assistant', steps: [
		['ai.connect_ha_make', 'Make a connection for Home Assistant under AI access and copy its token.'],
		['ai.connect_ha_give', 'Give the MCP client of Home Assistant this address, and the token to send in the header Authorization: Bearer:']]}
};

var aiCodes = 0;		// numbers the blocks of code, for their ids
var aiShownGuides = '';	// the guides drawn last, so a read that brings the same draws nothing

/* An address or a command, whole, with a button that copies it; label names
   it for a screen reader. Where the browser does not copy, the text is
   selected for a copy by hand. */
function aiCode(text, label) {
	var id = 'ai-code-' + (++aiCodes);
	var code = webuiEl('code', {}, text);
	var said = webuiEl('p', {className: 'webui-ai-copied', attrs: {role: 'status'}});
	var copy = webuiEl('button', {type: 'button', className: 'webui-btn', attrs: {'aria-describedby': id},
		on: {click: async function() {
			var done = await webuiCopyText(text);
			said.textContent = done ? webuiL('ai.copied', 'Copied.')
				: webuiL('ai.copy_refused', 'The browser did not allow copying: the text is selected, copy it with Ctrl+C.');
			if (!done) {
				var range = document.createRange();
				range.selectNodeContents(code);
				var sel = window.getSelection();
				sel.removeAllRanges();
				sel.addRange(range);
			}
		}}}, webuiMarkup(WEBUI_COPY_SVG), webuiEl('span', {}, webuiL('ai.copy', 'Copy')));
	return [webuiEl('span', {id: id, className: 'webui-visually-hidden'}, label),
		webuiEl('div', {className: 'webui-ai-code'}, webuiEl('pre', {}, code), copy),
		said];
}

// The guide of one client: its steps, then its command or, without one, the address
function aiGuideCard(g) {
	var known = AI_CLIENTS[g.id];
	var name = known ? known.name : g.id;
	var titleId = 'ai-guide-' + g.id;
	var steps = (known ? known.steps : [['ai.connect_other', 'Give the client this address and the token of a connection made for it, to send in the header Authorization: Bearer:']])
		.map(function(s) { return webuiEl('li', {}, webuiL(s[0], s[1])); });
	var given = g.command ? aiCode(g.command, webuiL('ai.connect_command_of', 'The command for %s').replace('%s', name))
		: aiCode(g.url, webuiL('ai.connect_address_of', 'The address for %s').replace('%s', name));
	return webuiEl('section', {className: 'webui-card webui-ai-guide', data: {client: g.id}, attrs: {'aria-labelledby': titleId}},
		webuiEl('header', {className: 'webui-card-header'},
			webuiEl('h2', {className: 'webui-card-title', id: titleId}, name)),
		webuiEl('div', {className: 'webui-card-body'}, webuiEl('ol', {}, steps), given));
}

/* The answer drawn: whether /mcp answers now, the address, and why it does not
   answer yet where it does not (the switches off, a password owed), then a
   guide per client. settings may be null: the reasons are left out then. */
function aiConnectShow(guides, settings) {
	var clients = guides.clients || [];
	var url = guides.lan_mcp_url || (clients[0] && clients[0].url) || '';
	var ready = clients.some(function(c) { return c.ready; });
	var pill = document.getElementById('aiReady');
	pill.className = 'webui-pill ' + (ready ? 'ok' : 'warn');
	pill.textContent = ready ? webuiL('ai.connect_ready', 'Answers now') : webuiL('ai.connect_not_ready', 'Not answering');
	pill.hidden = false;
	document.getElementById('aiPlaceholder').hidden = !!guides.lan_mcp_url;
	document.getElementById('aiOff').hidden = !settings || !!(settings.enabled && settings.allow_lan);
	document.getElementById('aiPasswordOwed').hidden = !settings || !settings.default_password;
	var shown = JSON.stringify([url, clients.map(function(c) { return [c.id, c.url, c.command]; })]);
	if (shown !== aiShownGuides) {
		aiShownGuides = shown;
		document.getElementById('aiUrlBlock').replaceChildren.apply(document.getElementById('aiUrlBlock'),
			url ? aiCode(url, webuiL('ai.connect_where', 'Address of the box for AI clients')) : []);
		var host = document.getElementById('aiGuides');
		host.querySelectorAll('.webui-ai-guide').forEach(function(c) { c.remove(); });
		clients.forEach(function(c) { host.appendChild(aiGuideCard(c)); });
	}
	document.getElementById('aiWhereState').replaceChildren();
	document.getElementById('aiWhere').hidden = false;
}

/* The guides and the settings: at load with a sign-in where the box asks for
   one, later quietly. A box without the AI access says so. Resolves whether the
   guides were read. */
async function aiConnectRead(quiet) {
	var state = document.getElementById('aiWhereState');
	try {
		var guides = quiet ? await _webuiV1Read('/ai/guides') : await webuiV1('GET', '/ai/guides');
		if (!guides)
			return false;
		var settings = await _webuiV1Read('/ai/settings').catch(function() { return null; });
		aiConnectShow(guides, settings);
		return true;
	} catch (e) {
		if (quiet)
			return false;
		state.replaceChildren(e.status === 404
			? webuiState('empty', webuiL('ai.absent', 'No AI access on this box'), webuiL('ai.absent_text', 'The software of this box was built without it.'))
			: webuiStateFor(e, {retry: aiConnectStart, title: webuiL('ai.connect_unread', 'The guides could not be read')}));
		return false;
	}
}

function aiConnectStart() {
	document.getElementById('aiWhereState').replaceChildren(webuiState('loading', webuiL('ai.connect_reading', 'Reading the guides'), ''));
	return aiConnectRead(false);
}

webuiAfterTexts(function() {
	aiConnectStart();
	// read again when the page comes back into view: the access may have been
	// switched in the meantime
	webuiFollow({reread: function() { return aiConnectRead(true); }, first: false});
});
