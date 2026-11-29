// ai-connect.js - the script of ai-connect.html: how an AI client in the
// home network is connected to the box
//
// Copyright (C) 2026 Thilo Graf
// License: GPL-2.0-or-later
//
// What it shows is GET /api/v1/ai/guides as the box answers it: the address
// of /mcp under the name and port the page reached the box by, BOX-ADDRESS
// where the box goes by no such name, the environment variable the commands
// take the token from, and for each client the command that adds the box. The
// page makes no address up and holds no token: the steps at the top keep the
// token in a file and put it into that variable, in a shell on Linux or macOS.
// GET /api/v1/ai/settings says why /mcp does not answer yet. Both need the
// system level, so the first read asks for a sign-in where the box refuses it.

/* The clients the box writes guides for, by their ids: the name of the card,
   the client as a sentence names it, a step after its command where it needs
   one, and what to know about it (where it keeps the token, what it asks
   before). %s stands for the client, %v for the variable. A client the box
   names and this table does not know is shown by its id, with the general
   step. */
var AI_CLIENTS = {
	'claude-code': {name: 'Claude Code', short: 'Claude Code',
		know: ['ai.connect_cc_know', 'Claude Code keeps the header, token included, in ~/.claude.json, for the folder the command ran in, or the Git repository around it; with --scope user before the name, for every folder.']},
	'codex': {name: 'Codex CLI', short: 'Codex',
		after: ['ai.connect_codex_start', 'Start Codex from a shell where %v is set: it keeps only the name of the variable and reads the token from it each time it runs. For every shell, put the line with export from above into the shell\'s profile, such as ~/.bashrc or ~/.zshrc.'],
		know: ['ai.connect_codex_know', 'Codex asks before a tool that removes something.']},
	'agy': {name: 'Antigravity CLI (agy)', short: 'agy',
		know: ['ai.connect_agy_know', 'agy keeps the header, token included, in plain text in ~/.gemini/config/mcp_config.json. It asks before each tool, unless its settings allow the tool as mcp(neutrino/<tool>).']}
};

// Where the steps at the top keep the token, readable by its owner alone
var AI_TOKEN_DIR = '~/.config/neutrino';
var AI_TOKEN_FILE = AI_TOKEN_DIR + '/mcp-token';

var aiCodes = 0;		// numbers the blocks of code, for their ids
var aiShownGuides = '';	// the guides drawn last, so a read that brings the same draws nothing

// A text with the client (%s) and the variable (%v) put in as they are
function aiText(key, fallback, client, variable) {
	return webuiL(key, fallback).replace(/%[sv]/g, function(m) {
		return m === '%s' ? client || '' : variable || '';
	});
}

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

/* The guide of one client: run its command where the variable is set, a step
   after it where the client needs one, and what to know about it. Where the
   answer names no variable, the run says nothing about one, and a step that is
   only about the variable is left out. A client this page has no words for gets
   the general step, then its command or, without one, the address. */
function aiGuideCard(g, variable) {
	var known = AI_CLIENTS[g.id];
	var name = known ? known.name : g.id;
	var titleId = 'ai-guide-' + g.id;
	var given = g.command ? aiCode(g.command, aiText('ai.connect_command_of', 'The command for %s', name))
		: aiCode(g.url, aiText('ai.connect_address_of', 'The address for %s', name));
	var body;
	if (known && g.command) {
		var run = variable
			? aiText('ai.connect_run', 'On the computer %s runs on, in the home network, run this in a shell where %v is set:', known.short, variable)
			: aiText('ai.connect_run_any', 'On the computer %s runs on, in the home network, run this:', known.short, variable);
		var after = variable ? known.after : null;
		// one step stands as a paragraph, two are numbered
		body = after
			? [webuiEl('ol', {}, webuiEl('li', {}, webuiEl('span', {}, run), given),
				webuiEl('li', {}, aiText(after[0], after[1], known.short, variable)))]
			: [webuiEl('p', {}, run)].concat(given);
		if (known.know)
			body.push(webuiEl('p', {className: 'webui-text-muted webui-ai-know'}, aiText(known.know[0], known.know[1], known.short, variable)));
	} else {
		body = [webuiEl('p', {}, webuiL('ai.connect_other', 'Give the client this address and the token of a connection made for it, to send in the header Authorization: Bearer:'))].concat(given);
	}
	return webuiEl('section', {className: 'webui-card webui-ai-guide', data: {client: g.id}, attrs: {'aria-labelledby': titleId}},
		webuiEl('header', {className: 'webui-card-header'},
			webuiEl('h2', {className: 'webui-card-title', id: titleId}, name)),
		webuiEl('div', {className: 'webui-card-body'}, body));
}

/* The steps that keep the token in a file and put it into the variable the
   commands take it from. The file is removed before it is written: umask sets
   the mode of a file cat creates, while one already there would keep its mode,
   a symlink there would be written through, and noclobber would refuse it.
   Without a variable named, the step that sets one is left out. */
function aiShowTokenSteps(variable) {
	var file = document.getElementById('aiTokenFile');
	file.replaceChildren.apply(file, aiCode('mkdir -p ' + AI_TOKEN_DIR + ' && (umask 077 && rm -f ' + AI_TOKEN_FILE + ' && cat > ' + AI_TOKEN_FILE + ')',
		webuiL('ai.connect_token_file_of', 'The command that keeps the token in a file')));
	var said = document.getElementById('aiTokenVarSaid');
	var block = document.getElementById('aiTokenVar');
	said.parentNode.hidden = !variable;
	said.textContent = variable ? aiText('ai.connect_token_var', 'Put the token into the variable %v of the shell you run a client\'s command in:', '', variable) : '';
	block.replaceChildren.apply(block, variable ? aiCode('export ' + variable + '="$(cat ' + AI_TOKEN_FILE + ')"',
		aiText('ai.connect_token_var_of', 'The command that puts the token into %v', '', variable)) : []);
	document.getElementById('aiToken').hidden = false;
}

// Other clients: the address and the header, with the token in place of <token>
function aiShowOther(url) {
	var code = document.getElementById('aiOtherCode');
	code.replaceChildren.apply(code, (url ? aiCode(url, webuiL('ai.connect_other_address', 'The address for other clients')) : [])
		.concat(aiCode('Authorization: Bearer <token>', webuiL('ai.connect_header_of', 'The header for other clients'))));
	document.getElementById('aiOther').hidden = false;
}

/* The answer drawn: whether /mcp answers now, the address, and why it does not
   answer yet where it does not (the switches off, a password owed), then the
   steps for the token, a guide per client and the card for other clients.
   settings may be null: the reasons are left out then. */
function aiConnectShow(guides, settings) {
	var clients = guides.clients || [];
	var url = guides.lan_mcp_url || (clients[0] && clients[0].url) || '';
	var variable = guides.token_variable || '';
	var ready = clients.some(function(c) { return c.ready; });
	var pill = document.getElementById('aiReady');
	pill.className = 'webui-pill ' + (ready ? 'ok' : 'warn');
	pill.textContent = ready ? webuiL('ai.connect_ready', 'Answers now') : webuiL('ai.connect_not_ready', 'Not answering');
	pill.hidden = false;
	document.getElementById('aiPlaceholder').hidden = !!guides.lan_mcp_url;
	document.getElementById('aiOff').hidden = !settings || !!(settings.enabled && settings.allow_lan);
	document.getElementById('aiPasswordOwed').hidden = !settings || !settings.default_password;
	var shown = JSON.stringify([url, variable, clients.map(function(c) { return [c.id, c.url, c.command]; })]);
	if (shown !== aiShownGuides) {
		aiShownGuides = shown;
		document.getElementById('aiUrlBlock').replaceChildren.apply(document.getElementById('aiUrlBlock'),
			url ? aiCode(url, webuiL('ai.connect_where', 'Address of the box for AI clients')) : []);
		aiShowTokenSteps(variable);
		var host = document.getElementById('aiGuides');
		var other = document.getElementById('aiOther');
		host.querySelectorAll('.webui-ai-guide').forEach(function(c) { c.remove(); });
		clients.forEach(function(c) { host.insertBefore(aiGuideCard(c, variable), other); });
		aiShowOther(url);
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
