// The script of timer.html.

// The timer list over /api/v1: GET /api/v1/timers, kept current by the
// timer events; made with POST, changed with PATCH (times
// and repetition only), removed with DELETE. Titles, channel names and
// folders go in as text.

// The head's number of set timers comes from this page's reads.
webuiTimersFollowed();

let allTimers = [];
let timersShown = false;	// the list was drawn once, so a failed read later keeps it
let currentFilter = 'all';
let openDetail = '';		// the timer whose details are open, kept across a refresh
let currentMode = 'tv';

const TIMER_TYPE_LABELS = WEBUI_TIMER_TYPE_LABELS;
const TIMER_STATE_LABELS = WEBUI_TIMER_STATE_LABELS;
// The kinds v1 names, as the numbers the shared labels, icons and filters use
const KIND_TYPES = {'shutdown': 1, 'zapto': 3, 'standby': 4, 'record': 5, 'remind': 6,
	'sleeptimer': 7, 'exec-plugin': 8, 'immediate-record': 9};
const TYPE_KINDS = {1: 'shutdown', 3: 'zapto', 4: 'standby', 5: 'record', 6: 'remind',
	7: 'sleeptimer', 8: 'exec-plugin'};
const REPEAT_NAMES = {0: 'once', 1: 'daily', 2: 'weekly', 3: 'biweekly', 4: 'fourweekly', 5: 'monthly'};
// the weekday bits of a repetition, Monday first
const WEEKDAY_BITS = [512, 1024, 2048, 4096, 8192, 16384, 32768];

// The weekdays' short names in the page's language (1 January 2024 was a Monday)
function weekdayNames() {
	const lang = document.documentElement.lang || 'en';
	return WEEKDAY_BITS.map((bit, i) => [bit, new Date(2024, 0, 1 + i).toLocaleDateString(lang, {weekday: 'short'})]);
}

// The filters: by kind, then by state; the list beside the timers and the
// choice above them on a phone are drawn from it
const FILTER_ICONS = {
	all: '<circle cx="12" cy="12" r="9"/><path d="M3 12h18M12 3a14 14 0 0 1 0 18M12 3a14 14 0 0 0 0 18"/>',
	'type-5': '<circle cx="12" cy="12" r="6" fill="currentColor"/>',
	'type-3': '<path d="M7 5v14l11-7z"/>',
	'type-4': '<path d="M12 3v9M6.3 6.3a8 8 0 1 0 11.4 0"/>',
	'type-6': '<path d="M18 8a6 6 0 0 0-12 0c0 7-3 9-3 9h18s-3-2-3-9M13.7 21a2 2 0 0 1-3.4 0"/>',
	'state-scheduled': '<circle cx="12" cy="12" r="9"/><path d="M12 7v5l3 2"/>',
	'state-running': '<path d="M7 5v14l11-7z"/>',
	'state-finished': '<path d="M22 11.1V12a10 10 0 1 1-5.9-9.1M22 4 12 14l-3-3"/>'
};
function filters() {
	return {
		types: [['all', webuiL('tm.all', 'All')], ['type-5', TIMER_TYPE_LABELS[5]], ['type-3', TIMER_TYPE_LABELS[3]],
			['type-4', TIMER_TYPE_LABELS[4]], ['type-6', TIMER_TYPE_LABELS[6]]],
		states: [['state-scheduled', webuiL('tm.planned', 'Planned')], ['state-running', webuiL('tm.active', 'Active')],
			['state-finished', webuiL('tm.expired', 'Done')]]
	};
}

function renderFilters() {
	const f = filters();
	const button = item => webuiEl('li', {}, webuiEl('button', {type: 'button', data: {filter: item[0]},
		attrs: {'aria-pressed': item[0] === currentFilter ? 'true' : 'false'}, on: {click: () => setFilter(item[0])}},
		webuiMarkup('<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true">' + FILTER_ICONS[item[0]] + '</svg>'),
		webuiEl('span', {}, item[1]),
		webuiEl('span', {className: 'webui-filter-count', id: 'count-' + item[0]}, '0')));
	const types = document.getElementById('filterTypes');
	const states = document.getElementById('filterStates');
	types.replaceChildren.apply(types, f.types.map(button));
	states.replaceChildren.apply(states, f.states.map(button));
	webuiArrowKeys(types.parentElement, '.webui-filter-list button');
	const sel = document.getElementById('filterSelect');
	sel.replaceChildren(
		webuiEl('optgroup', {attrs: {label: webuiL('tm.type', 'Type')}}, f.types.map(i => webuiEl('option', {value: i[0]}, i[1]))),
		webuiEl('optgroup', {attrs: {label: webuiL('tm.state', 'State')}}, f.states.map(i => webuiEl('option', {value: i[0]}, i[1]))));
	sel.value = currentFilter;
	sel.onchange = () => setFilter(sel.value);
}

function typeNumber(t) {
	return KIND_TYPES[t.kind] || parseInt(t.kind, 10) || 0;
}

function repeatText(t) {
	const r = t.repeat || 0;
	if (r >= 256) {
		const days = weekdayNames().filter(d => (r & d[0]) !== 0).map(d => d[1]);
		return (WEBUI_REPEAT_LABELS.weekly || 'Weekly') + ' (' + days.join(', ') + ')';
	}
	return WEBUI_REPEAT_LABELS[REPEAT_NAMES[r] || 'once'] || '';
}

function dateOf(sec) {
	const d = new Date(sec * 1000);
	return webuiPad2(d.getDate()) + '.' + webuiPad2(d.getMonth() + 1) + '.' + d.getFullYear();
}
const clock = webuiClock;

// A timer without a channel names "0"
function channelOf(t) {
	return t.channel_id && t.channel_id !== '0' ? t.channel_id : '';
}

// The list drawn comes from a read that answered; a later read that fails
// leaves it as it is and says that it may be out of date
function markStale(stale) {
	const mark = document.getElementById('timerStale');
	// said once: a read that fails again leaves the mark as it is, so a
	// screen reader is not told again
	if (!mark || stale === mark.hasChildNodes()) return;
	const why = webuiL('tm.stale_why', 'The timers could not be read again. The list may be out of date.');
	mark.replaceChildren.apply(mark, stale ? [
		webuiEl('span', {className: 'webui-pill warn', title: why}, webuiL('tm.stale', 'Out of date')),
		webuiEl('span', {className: 'webui-visually-hidden'}, '. ' + why)] : []);
}

// A read that fails keeps a list drawn before; the first one says why
let timersRead = 0;	// an older answer arriving after a newer one is dropped
let timersBehind = false;	// the page's own last read failed and none has answered since: the list, or the error in its place, may be behind the box
let headSeq = 0;	// the newest answer of the head's that the page took (view.seq)
async function loadTimers() {
	const read = ++timersRead;
	const list = document.getElementById('timerList');
	try {
		const r = await webuiV1('GET', '/timers');
		const items = (r && r.items) || [];
		await webuiEnsureNames(items.map(channelOf));
		if (read !== timersRead) return;
		allTimers = items;
		timersShown = true;
		timersBehind = false;
		webuiTimersSeen(items);
		updateFilterCounts();
		renderTimerList();
		markStale(false);
	} catch (e) {
		if (read !== timersRead) return;	// a newer read has the list
		timersBehind = true;
		webuiTimersSeen(null);
		if (timersShown) {
			console.warn('timers not read again:', e.message);
			markStale(true);
			return;
		}
		list.replaceChildren(webuiEl('li', {}, webuiStateFor(e, {title: webuiL('timer.unavail', 'Timers not available'), retry: loadTimers})));
	}
}

// After a failed read of the page's own the head reads the list once more
// (for its number). Its answers are the page's list while the page is
// behind, so with a live stream the mark, or the error, does not wait for
// the next timer event; the page makes no read for it. An answer counts only
// if it was read after the last one taken (a second failed read of the page
// makes the head read once more, and asking for names can reorder two
// answers), and only a read of the page's own that answers ends being behind.
async function takeHeadsList(view) {
	if (!timersBehind || !view.known || view.stale) return;
	const read = timersRead;
	await webuiEnsureNames(view.items.map(channelOf));
	// a read of the page's own started or answered meanwhile: that one counts
	if (!timersBehind || read !== timersRead || view.seq <= headSeq) return;
	headSeq = view.seq;
	allTimers = view.items;
	timersShown = true;
	updateFilterCounts();
	renderTimerList();
	markStale(false);
}

function updateFilterCounts() {
	const counts = {all: allTimers.length};
	allTimers.forEach(t => {
		const typeNum = typeNumber(t);
		const state = t.state || 0;
		const typeKey = 'type-' + (typeNum === 9 ? 5 : typeNum);
		counts[typeKey] = (counts[typeKey] || 0) + 1;
		const stateKey = state <= 1 ? 'state-scheduled' : (state === 2 ? 'state-running' : 'state-finished');
		counts[stateKey] = (counts[stateKey] || 0) + 1;
	});
	document.querySelectorAll('.webui-filter-count').forEach(el => {
		el.textContent = counts[el.id.replace('count-', '')] || 0;
	});
}

function getFilteredTimers() {
	if (currentFilter === 'all') return allTimers.slice();
	return allTimers.filter(t => {
		const typeNum = typeNumber(t);
		const state = t.state || 0;
		if (currentFilter.startsWith('type-')) {
			const filterType = parseInt(currentFilter.split('-')[1]);
			if (filterType === 5) return typeNum === 5 || typeNum === 9;
			return typeNum === filterType;
		}
		if (currentFilter === 'state-scheduled') return state <= 1;
		if (currentFilter === 'state-running') return state === 2;
		if (currentFilter === 'state-finished') return state >= 3;
		return true;
	});
}

function setFilter(filter) {
	currentFilter = filter;
	document.querySelectorAll('.webui-filter-list button').forEach(b => {
		b.setAttribute('aria-pressed', b.dataset.filter === filter ? 'true' : 'false');
	});
	const sel = document.getElementById('filterSelect');
	if (sel) sel.value = filter;
	renderTimerList();
}

const SVG_EXPAND = '<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" aria-hidden="true"><polyline points="6,9 12,15 18,9"/></svg>';
const SVG_EDIT = '<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" aria-hidden="true"><path d="M11 4H4a2 2 0 00-2 2v14a2 2 0 002 2h14a2 2 0 002-2v-7"/><path d="M18.5 2.5a2.121 2.121 0 013 3L12 15l-4 1 1-4 9.5-9.5z"/></svg>';
const SVG_STOP = '<svg viewBox="0 0 24 24" fill="currentColor" aria-hidden="true"><rect x="6" y="6" width="12" height="12" rx="1"/></svg>';
const SVG_DELETE = '<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" aria-hidden="true"><polyline points="3,6 5,6 21,6"/><path d="M19,6v14a2,2 0 0,1-2,2H7a2,2 0 0,1-2-2V6m3,0V4a2,2 0 0,1,2-2h4a2,2 0 0,1,2,2v2"/></svg>';

// The focus is put back without scrolling (preventScroll): the list stays
// where the user has it, and the next Tab starts from the new place.
// The buttons of a row that keep the focus when the row is drawn anew
const FOCUS_BUTTONS = ['webui-timer-more', 'webui-timer-stop', 'webui-timer-delete', 'webui-menu-btn'];

// The list is empty and held the focus: its action (New timer) takes it,
// else the filter that is on (the choice above the list on a phone)
function focusEmpty(list) {
	const target = list.querySelector('.webui-state button') ||
		Array.from(document.querySelectorAll('#filterStates [aria-pressed="true"], #filterTypes [aria-pressed="true"], #filterSelect'))
			.find(el => el.getClientRects().length > 0);
	if (target) target.focus({preventScroll: true});
}

// The list was empty, its action (New timer) held the focus, and rows came:
// the focus goes to the page's own New timer button that is shown (in the
// filter card, on a phone in the list's header), which is the same action
function focusNewTimer() {
	const btn = Array.from(document.querySelectorAll('.webui-filter-new .webui-btn, .webui-timer-new-small'))
		.find(el => el.getClientRects().length > 0);
	if (btn) btn.focus({preventScroll: true});
}

// A question (a sheet) gives the focus back to the button that opened it,
// which the list may have drawn anew while it was open: the focus goes to the
// row's new button of that kind (kinds: the classes it may have now, the
// first the row has wins), else to its details button; a row that is gone
// gives it to the first row's details button, an empty list to its action
function focusRowAgain(id, kinds) {
	if (document.activeElement && document.activeElement !== document.body) return;
	const list = document.getElementById('timerList');
	const row = list.querySelector('.webui-timer-row[data-id="' + CSS.escape(String(id)) + '"]');
	const btn = row ? kinds.map(c => row.querySelector('.' + c)).find(Boolean) || row.querySelector('.webui-timer-more')
		: list.querySelector('.webui-timer-more');
	if (btn) btn.focus({preventScroll: true});
	else focusEmpty(list);
}

function renderTimerList() {
	const list = document.getElementById('timerList');
	const countEl = document.getElementById('timerCount');
	const timers = getFilteredTimers();

	// running first, then the nearest start
	timers.sort((a, b) => {
		if (a.state === 2 && b.state !== 2) return -1;
		if (b.state === 2 && a.state !== 2) return 1;
		return a.start - b.start;
	});
	countEl.textContent = String(timers.length);

	// a row drawn anew keeps its details open, and the focus on its button
	const active = document.activeElement;
	const focused = active && active.closest('.webui-timer-row') ? active : null;
	// the action of an empty list is drawn anew with the list
	const action = active && active.closest('#timerList .webui-state.empty') ? active : null;
	const focusRow = focused ? focused.closest('.webui-timer-row').dataset.id : '';
	// the focus stays on the same kind of button; on any other (Edit) it
	// stays on the row's details button
	const focusClass = focused ? FOCUS_BUTTONS.find(c => focused.classList.contains(c)) || 'webui-timer-more' : '';
	// where the focus goes when its row is gone: a neighbouring row, the next first
	const near = focused ? [focused.closest('.webui-timer-row').nextElementSibling, focused.closest('.webui-timer-row').previousElementSibling]
		.filter(Boolean).map(r => r.dataset.id) : [];

	if (timers.length === 0) {
		list.replaceChildren(webuiEl('li', {}, currentFilter === 'all'
			? webuiState('empty', webuiL('dash.no_timers', 'No timers programmed'), webuiL('tm.empty_hint', 'Add one with “New timer”, or choose a programme in the EPG.'),
				{action: {label: webuiL('timer.new', 'New timer'), onClick: () => openTimerModal(),
					tip: webuiL('tip.timer_new', 'A timer for a recording, a switch, standby or a reminder')}})
			: webuiState('empty', webuiL('tm.none_found', 'No timers found'), '')));
		// the last row went with the focus, or the list's action was drawn
		// anew: the focus goes to the list's action, else to the filter
		if ((focused || action) && !document.contains(focused || action))
			focusEmpty(list);
		return;
	}
	if (list.querySelector('.webui-state'))
		list.replaceChildren();
	webuiSync(list, timers, t => String(t.id), timerRow);
	// a row drawn anew has a new Stop button, which shows the stop under way
	stopping.forEach(id => {
		const btn = stopButton(id);
		if (btn) webuiStopShownFor(btn, STOP_KEY + id);
	});
	const open = openDetail && list.querySelector('.webui-timer-row[data-id="' + CSS.escape(openDetail) + '"]');
	if (open) {
		open.classList.add('row-expanded');
		open.querySelector('.webui-timer-more').setAttribute('aria-expanded', 'true');
	}
	if (action) focusNewTimer();
	if (focusClass && !document.contains(focused)) {
		const rowOf = id => list.querySelector('.webui-timer-row[data-id="' + CSS.escape(String(id)) + '"]');
		// the same button of the row, else its details button (a row that no
		// longer has its Stop button); a row that is gone gives the focus to a
		// neighbour's details button, so it does not fall to the top of the page
		const row = rowOf(focusRow);
		const again = row ? row.querySelector('.' + focusClass) || row.querySelector('.webui-timer-more')
			: near.map(rowOf).filter(Boolean).map(r => r.querySelector('.webui-timer-more'))[0];
		if (again) again.focus({preventScroll: true});
	}
}

function detail(label, value) {
	return [webuiEl('dt', {}, label), webuiEl('dd', {}, value)];
}

// Whether the box schedules a timer again when it has finished, instead of
// removing it: it repeats, and this run was not its last (a count of 1 is)
function timerRepeats(t) {
	return !!t.repeat && t.repeat_count !== 1;
}

function timerRow(timer) {
	const typeNum = typeNumber(timer);
	const state = timer.state || 0;
	// a finished timer (3) that repeats is scheduled again, not removed: its
	// row keeps Delete, which ends the series
	const again = state === 3 && timerRepeats(timer);
	const channel = webuiNames[channelOf(timer)] || '';
	const typeLabel = TIMER_TYPE_LABELS[typeNum] || WEBUI_TIMER_TYPES[typeNum] || String(timer.kind);
	const title = timer.title || channel || typeLabel;
	const stateLabel = TIMER_STATE_LABELS[state] || '';
	const rep = repeatText(timer);
	const timeRange = clock(timer.start) + (timer.stop ? ' – ' + clock(timer.stop) : '');
	const isRecording = typeNum === 5 || typeNum === 9;
	// the recording a running timer carries, as the page's shared read of
	// the recordings has it: a timer that runs is not yet a recording made.
	// Known from before a failed read, the pill says so (stale).
	const recs = webuiRecordingsNow();
	const recorded = state === 2 && isRecording && recs.items.some(r => r.id === timer.id);
	const recStale = webuiL('rec.status_stale', 'Recording status could not be refreshed');

	const badges = [];
	if (timer.repeat) badges.push(webuiEl('span', {className: 'webui-pill'}, rep));
	if (state === 2) badges.push(webuiEl('span', {className: 'webui-pill ' + (isRecording || timer.kind === 'zapto' ? 'webui-timer-mark running' : 'ok')}, stateLabel));
	else if (state >= 3) badges.push(webuiEl('span', {className: 'webui-pill'}, stateLabel));
	if (recorded) badges.push(webuiEl('span', {className: 'webui-pill rec' + (recs.stale ? ' stale' : ''), title: recs.stale ? recStale : null},
		webuiL('bc.recording', 'Recording'), recs.stale ? webuiEl('span', {className: 'webui-visually-hidden'}, '. ' + recStale) : null));

	// one main action, the others in the menu
	const actions = [];
	if (state === 2 && isRecording) {
		actions.push(actionButton('webui-btn danger webui-timer-stop', SVG_STOP, webuiL('tm.stop', 'Stop'), webuiL('dash.record_stop', 'Stop recording') + ': ' + title,
			e => stopRecording(timer.id, title, e.currentTarget)));
	} else if (state < 2) {
		actions.push(actionButton('webui-btn', SVG_EDIT, webuiL('tm.edit', 'Edit'), webuiL('tm.edit_title', 'Edit timer') + ': ' + title, () => editTimer(timer.id)));
		actions.push(webuiMenuButton(webuiL('bq.more', 'More for %s').replace('%s', title), [
			{label: webuiL('tm.delete_title', 'Delete timer'), icon: SVG_DELETE, danger: true, onClick: () => deleteTimer(timer.id, title)}]));
	} else if (state === 2 || again) {
		actions.push(actionButton('webui-btn webui-timer-delete', SVG_DELETE, webuiL('fm.delete', 'Delete'), webuiL('tm.delete_title', 'Delete timer') + ': ' + title,
			() => deleteTimer(timer.id, title)));
	}
	// no action for a timer the box has finished (3) or is removing (4) and
	// does not schedule again: its timer thread removes it within one pass, so
	// Delete would mostly find it gone

	const details = [].concat(
		detail(webuiL('tm.type', 'Type'), typeLabel),
		detail(webuiL('tm.state', 'State'), stateLabel),
		detail(webuiL('tm.start', 'Start'), dateOf(timer.start) + ' ' + clock(timer.start)),
		timer.stop ? detail(webuiL('tm.end', 'End'), dateOf(timer.stop) + ' ' + clock(timer.stop)) : [],
		timer.announce ? detail(webuiL('tm.announce', 'Announcement'), dateOf(timer.announce) + ' ' + clock(timer.announce)) : [],
		detail(webuiL('tm.repeat', 'Repeat'), rep + (timer.repeat && timer.repeat_count ? ' (' + timer.repeat_count + ')' : '')),
		channel ? detail(webuiL('msg.channel', 'Channel'), channel) : [],
		channelOf(timer) ? detail(webuiL('tm.channel_id', 'Channel ID'), timer.channel_id) : [],
		timer.recording_dir ? detail(webuiL('tm.rec_dir', 'Recording folder'), timer.recording_dir) : [],
		timer.epg_id && timer.epg_id !== '0' ? detail(webuiL('tm.epg_id', 'EPG id'), timer.epg_id) : [],
		detail(webuiL('tm.timer_id', 'Timer id'), String(timer.id)));

	const detailId = 'detail-' + timer.id;
	const more = webuiEl('button', {type: 'button', className: 'webui-timer-more',
		attrs: {'aria-expanded': 'false', 'aria-controls': detailId, 'aria-label': webuiL('tm.details', 'Details') + ': ' + title},
		on: {click: toggleTimerDetail}}, webuiMarkup(SVG_EXPAND));

	return webuiEl('li', {className: 'webui-timer-row' + (state === 2 ? ' state-running' : (state >= 3 ? ' state-finished' : '')),
		data: {id: String(timer.id)}},
		webuiEl('div', {className: 'webui-timer-main'},
			webuiMarkup(webuiGetTimerIconHtml(WEBUI_TIMER_TYPES[typeNum] || '')),
			webuiEl('div', {className: 'webui-timer-row-info'},
				webuiEl('div', {className: 'webui-timer-row-title'}, title),
				webuiEl('div', {className: 'webui-timer-row-meta'},
					webuiEl('span', {className: 'webui-timer-row-channel'}, [channel, typeLabel].filter(Boolean).join(' · ')),
					badges)),
			webuiEl('div', {className: 'webui-timer-row-time'},
				webuiEl('div', {className: 'webui-timer-row-date'}, dateOf(timer.start)),
				webuiEl('div', {className: 'webui-timer-row-hours'}, timeRange)),
			webuiEl('div', {className: 'webui-timer-actions'}, actions),
			more),
		state >= 3 ? webuiEl('p', {className: 'webui-timer-row-hint'}, again ? webuiL('tm.repeat_hint', 'The box schedules the next repeat by itself.')
			: webuiL('tm.finished_hint', 'The box removes done timers by itself after a few seconds.')) : null,
		webuiEl('div', {className: 'webui-timer-detail', id: detailId},
			webuiEl('dl', {className: 'webui-kv webui-timer-detail-grid'}, details)));
}

function actionButton(cls, svg, label, name, onClick) {
	return webuiEl('button', {type: 'button', className: cls, title: name, attrs: {'aria-label': name}, on: {click: onClick}},
		webuiMarkup(svg), webuiEl('span', {className: 'btn-label'}, label));
}

// The details of one row at a time, opened and closed by its button
function toggleTimerDetail(event) {
	const btn = event.currentTarget;
	const row = btn.closest('.webui-timer-row');
	if (!row) return;
	const open = !row.classList.contains('row-expanded');
	document.querySelectorAll('.webui-timer-row.row-expanded').forEach(r => {
		r.classList.remove('row-expanded');
		const b = r.querySelector('.webui-timer-more');
		if (b) b.setAttribute('aria-expanded', 'false');
	});
	row.classList.toggle('row-expanded', open);
	btn.setAttribute('aria-expanded', open ? 'true' : 'false');
	openDetail = open ? row.dataset.id : '';
}

// The questions are sheets; a title goes in as text
function ask(heading, text, label, danger) {
	return new Promise(resolve => {
		webuiSheet({title: heading, body: webuiEl('p', {}, text),
			actions: [{label: webuiL('tm.cancel', 'Cancel'), value: false},
				{label: label, value: true, primary: true, danger: !!danger}],
			onClose: result => resolve(result === true)});
	});
}

// The recordings being stopped from this list, by the id of their timer. The
// box confirms a stop (webuiStopRecordingConfirmed); the key tells one
// timer's stop from another's, so a row drawn anew while it is under way
// shows it on its new button (webuiStopShownFor).
const STOP_KEY = 'timer:';
const stopping = new Set();
// The box's timer thread looks at its timers every 20 s and removes a finished
// one in that pass: a page that hears of no timer event reads the list again
// after that.
const CLEANUP_WAIT = 22000;

function stopButton(id) {
	return document.querySelector('.webui-timer-row[data-id="' + CSS.escape(String(id)) + '"] .webui-timer-stop');
}

async function stopRecording(id, title, pressed) {
	const key = String(id);
	if (stopping.has(key)) return;	// the button says the stop is under way: nothing to ask
	const sure = await ask(webuiL('dash.record_stop', 'Stop recording'), webuiL('tm.stop_ask', 'Stop the recording "%s"?').replace('%s', title), webuiL('tm.stop', 'Stop'), true);
	focusRowAgain(id, ['webui-timer-stop']);
	if (!sure) return;
	stopping.add(key);
	let result;
	try {
		// the row may have been drawn anew while the question was open
		result = await webuiStopRecordingConfirmed(id, {button: stopButton(id) || pressed, title: title, channel: STOP_KEY + key});
	} finally {
		stopping.delete(key);
	}
	// With a stream the timer events read the list: that the timer is done,
	// then that it is gone. Without one the page reads once now and once
	// after the box's clean-up. A recording that was gone already shows that
	// the list is behind, with a stream or without.
	const live = webuiV1EventsLive();
	if (result === 'gone' || (result === 'stopped' && !live)) {
		loadTimers();
		if (!live)
			setTimeout(loadTimers, CLEANUP_WAIT);
	}
}

async function deleteTimer(id, title) {
	const sure = await ask(webuiL('tm.delete_title', 'Delete timer'), webuiL('tm.delete_ask', 'Delete the timer "%s"?').replace('%s', title), webuiL('fm.delete', 'Delete'), true);
	focusRowAgain(id, ['webui-timer-delete', 'webui-menu-btn']);
	if (!sure) return;
	try {
		await webuiV1('DELETE', '/timers/' + encodeURIComponent(id));
	} catch (e) {
		// The box had removed it already, as it does a finished timer by
		// itself: what was asked for is done, so say it and read again. Any
		// other refusal, a 404 of another kind too (a box without the
		// route), is one.
		if (e.code !== 'no-such-timer') {
			webuiToastError(webuiL('tm.delete_title', 'Delete timer'), e);
			return;
		}
		webuiShowToast(webuiL('tm.gone', 'The timer had already been removed.'), 'note');
	}
	await loadTimers();
}

// Initialize: the list follows the timer events, which also say when a
// recording a timer carries begins or ends; it is read again when the
// stream comes back after a gap and, without one, when the page comes into
// view and every minute (webuiFollow, which makes the first read once the
// stream is set up)
webuiAfterTexts(function() {
	renderFilters();
	document.getElementById('timerList').replaceChildren(webuiEl('li', {}, webuiState('loading', webuiL('tm.loading', 'Loading timers...'), '')));
	// the timers are one stop of Tab: Up and Down go from row to row, Left
	// and Right to the buttons of a row (Edit, More, Details)
	webuiArrowKeys(document.getElementById('timerList'), '.webui-timer-actions button, .webui-timer-more', '', {near: true});
	// a running timer's recording is marked from the page's shared read,
	// which follows the stream itself
	webuiOnRecordings(() => { if (timersShown) renderTimerList(); });
	webuiOnTimers(takeHeadsList);
	webuiV1Events({'timer-changed': loadTimers});
	webuiFollow({reread: loadTimers, every: 60000});
});
webuiV1('GET', '/channels/current').then(ch => {
	currentMode = ch && (ch.kind === 'radio' || ch.kind === 'webradio') ? 'radio' : 'tv';
}).catch(() => {});

if (typeof webuiSetRefreshCallback === 'function') {
	webuiSetRefreshCallback(function() {
		webuiRecordingsRead();
		return loadTimers();
	});
}

// ===== Timer Modal =====
let timerModalEditId = null;
let timerModalTimes = {};	// start and stop of the timer being changed
let cachedRecDirs = null;
let releaseTimerModal = null;

function buildTimerModalHtml() {
	const now = new Date(webuiBoxNow());
	const todayStr = webuiFormatDateInput(now);
	const nowTime = webuiFormatTime(now);
	const stop = new Date(now.getTime() + 2 * 3600000);
	const stopDate = webuiFormatDateInput(stop);
	const stopTime = webuiFormatTime(stop);
	const type = n => escapeHtml(TIMER_TYPE_LABELS[n] || '');
	// the kinds a timer can be made as, by their names in the page's
	// language; a new one records unless another kind is chosen
	const lang = document.documentElement.lang || undefined;
	const types = [5, 3, 4, 6, 7, 8, 1]
		.sort((a, b) => (TIMER_TYPE_LABELS[a] || '').localeCompare(TIMER_TYPE_LABELS[b] || '', lang))
		.map(n => `<option value="${n}"${n === 5 ? ' selected' : ''}>${type(n)}</option>`).join('');
	const days = weekdayNames().map(d => `<label><input type="checkbox" name="tmWd" value="${d[0]}"><span>${escapeHtml(d[1])}</span></label>`).join('');

	return `
	<div class="webui-modal-header">
		<h3 id="timerModalTitle">${webuiLH('tm.new', 'New timer')}</h3>
		<button type="button" class="webui-modal-close" onclick="closeTimerModal()" aria-label="${webuiLH('msg.close', 'Close')}">
			<svg viewBox="0 0 24 24" width="20" height="20" fill="none" stroke="currentColor" stroke-width="2" aria-hidden="true"><path d="M18 6L6 18M6 6l12 12"/></svg>
		</button>
	</div>
	<div class="webui-modal-body">
		<div class="webui-form-section">
			<div class="webui-form-row">
				<label for="tmType">${webuiLH('tm.type', 'Type')}</label>
				<select id="tmType" onchange="onTimerTypeChange()" data-fixed>${types}</select>
			</div>
		</div>

		<div class="webui-form-section">
			<div class="webui-form-section-title">${webuiLH('tm.times', 'Times')}</div>
			<div class="webui-form-row">
				<label for="tmAlDate">${webuiLH('tm.start', 'Start')}</label>
				<div class="webui-time-group">
					<input type="date" id="tmAlDate" value="${todayStr}" onchange="stopDayFollows()">
					<input type="time" id="tmAlTime" value="${nowTime}" onchange="stopDayFollows()" aria-label="${webuiLH('tm.start_time', 'Start time')}">
				</div>
			</div>
			<div class="webui-form-row" id="tmStopRow">
				<label for="tmStDate">${webuiLH('tm.end', 'End')}</label>
				<div class="webui-time-group">
					<input type="date" id="tmStDate" value="${stopDate}" onchange="stopDaySet()">
					<input type="time" id="tmStTime" value="${stopTime}" onchange="stopDayFollows()" aria-label="${webuiLH('tm.end_time', 'End time')}">
				</div>
			</div>
		</div>

		<div class="webui-form-section">
			<div class="webui-form-section-title">${webuiLH('tm.repeat', 'Repeat')}</div>
			<div class="webui-form-row">
				<label for="tmRepeat">${webuiLH('tm.how_often', 'How often')}</label>
				<select id="tmRepeat" onchange="onRepeatChange()">
					<option value="0">${webuiLH('tm.once', 'Once')}</option>
					<option value="1">${webuiLH('tm.daily', 'Daily')}</option>
					<option value="2">${webuiLH('tm.weekly', 'Weekly')}</option>
					<option value="3">${webuiLH('tm.biweekly', 'Every two weeks')}</option>
					<option value="4">${webuiLH('tm.fourweekly', 'Every four weeks')}</option>
					<option value="5">${webuiLH('tm.monthly', 'Monthly')}</option>
					<option value="256">${webuiLH('tm.weekdays', 'Weekdays')}</option>
				</select>
			</div>
			<fieldset class="webui-form-row webui-form-hidden" id="tmWeekdaysRow">
				<legend class="webui-visually-hidden">${webuiLH('tm.days', 'Days')}</legend>
				<span aria-hidden="true">${webuiLH('tm.days', 'Days')}</span>
				<div class="webui-form-weekdays">${days}</div>
			</fieldset>
			<div class="webui-form-row webui-form-hidden" id="tmRepcountRow">
				<label for="tmRepcount">${webuiLH('tm.count', 'Count')}</label>
				<input type="number" id="tmRepcount" min="0" max="999" value="0" placeholder="${webuiLH('tm.unlimited', '0 = unlimited')}" aria-describedby="tmRepcountHint">
				<span id="tmRepcountHint" hidden>${webuiLH('tm.unlimited', '0 = unlimited')}</span>
			</div>
		</div>

		<div class="webui-form-section" id="tmChannelSection">
			<div class="webui-form-section-title">${webuiLH('msg.channel', 'Channel')}</div>
			<div class="webui-form-row">
				<label for="tmBouquet">${webuiLH('nav.bouquets', 'Bouquets')}</label>
				<select id="tmBouquet" onchange="onBouquetChange()" data-fixed>
					<option value="">${webuiLH('msg.loading', 'Loading...')}</option>
				</select>
			</div>
			<div class="webui-form-row">
				<label for="tmChannel">${webuiLH('msg.channel', 'Channel')}</label>
				<select id="tmChannel" data-fixed>
					<option value="">${webuiLH('timer.choose_bq', 'Choose bouquet...')}</option>
				</select>
			</div>
		</div>

		<div class="webui-form-section" id="tmRecordSection">
			<div class="webui-form-section-title">${webuiLH('tm.rec_options', 'Recording options')}</div>
			<div class="webui-form-row">
				<label for="tmRecDir">${webuiLH('fm.folder', 'Folder')}</label>
				<select id="tmRecDir" data-fixed onchange="onRecDirChange(this)">
					<option value="">${webuiLH('tm.dir_default', 'Default')}</option>
				</select>
			</div>
			<div class="webui-form-check">
				<input type="checkbox" id="tmRecSafety" checked data-fixed aria-describedby="tmRecSafetyVals">
				<label for="tmRecSafety">${webuiLH('tm.safety', 'Recording margin (before/after)')}</label>
				<span class="webui-text-muted" id="tmRecSafetyVals" hidden></span>
			</div>
			<div class="webui-form-check">
				<input type="checkbox" id="tmAutoAdjust" data-fixed>
				<label for="tmAutoAdjust">${webuiLH('tm.auto_adjust', 'Adjust to EPG automatically')}</label>
			</div>
		</div>

		<div class="webui-form-section webui-form-hidden" id="tmStandbySection">
			<div class="webui-form-section-title">${type(4)}</div>
			<div class="webui-form-row">
				<label for="tmStandbyOn">${webuiLH('tm.sb_action', 'Action')}</label>
				<select id="tmStandbyOn" data-fixed>
					<option value="1">${webuiLH('tm.sb_on', 'Enter standby')}</option>
					<option value="0">${webuiLH('tm.sb_off', 'Leave standby')}</option>
				</select>
			</div>
		</div>

		<div class="webui-form-section webui-form-hidden" id="tmMessageSection">
			<div class="webui-form-section-title">${type(6)}</div>
			<div class="webui-form-row">
				<label for="tmMessage">${webuiLH('tools.message', 'Message')}</label>
				<input type="text" id="tmMessage" maxlength="30" placeholder="${webuiLH('tools.message_ph', 'Enter message…')}" data-fixed>
			</div>
		</div>

		<div class="webui-form-section webui-form-hidden" id="tmPluginSection">
			<div class="webui-form-section-title">${type(8)}</div>
			<div class="webui-form-row">
				<label for="tmPlugin">${webuiLH('tm.plugin_name', 'Name')}</label>
				<input type="text" id="tmPlugin" maxlength="30" placeholder="${webuiLH('tm.plugin_ph', 'Name of the plugin')}" data-fixed>
			</div>
		</div>
		<p class="webui-form-error" id="tmError" role="alert" hidden></p>
	</div>
	<div class="webui-modal-footer">
		<button type="button" onclick="closeTimerModal()">${webuiLH('tm.cancel', 'Cancel')}</button>
		<button type="button" class="btn-primary" id="tmSubmitBtn" onclick="submitTimer()">${webuiLH('bqe.save', 'Save')}</button>
	</div>`;
}

function openTimerModal(editTimer) {
	timerModalEditId = null;
	timerModalTimes = {};
	timerStopDays = null;
	timerStopFirst = false;
	const backdrop = document.createElement('div');
	backdrop.className = 'webui-modal-backdrop open';
	backdrop.id = 'timerModalBackdrop';
	backdrop.onclick = function(e) {
		if (e.target === backdrop) closeTimerModal();
	};
	const modal = document.createElement('div');
	modal.className = 'webui-modal';
	// a template of constants and the clock; nothing from the box
	modal.innerHTML = buildTimerModalHtml();
	backdrop.appendChild(modal);
	document.body.appendChild(backdrop);

	loadBouquets();
	const recSettings = loadRecordSettings();
	loadRecordDirs(recSettings);
	showRecordMargins(recSettings);
	onTimerTypeChange();

	if (editTimer) {
		timerModalEditId = editTimer.id;
		timerModalTimes = {start: editTimer.start, stop: editTimer.stop};
		document.getElementById('timerModalTitle').textContent = webuiL('tm.edit_title', 'Edit timer');
		document.getElementById('tmSubmitBtn').textContent = webuiL('tm.change', 'Change');
		populateEditData(editTimer);
	}
	releaseTimerModal = webuiDialogA11y(modal, {close: closeTimerModal, focus: document.getElementById(editTimer ? 'tmAlDate' : 'tmType')});
}

function closeTimerModal() {
	const backdrop = document.getElementById('timerModalBackdrop');
	if (backdrop) backdrop.remove();
	timerModalEditId = null;
	if (releaseTimerModal) {
		releaseTimerModal();
		releaseTimerModal = null;
	}
}

function onTimerTypeChange() {
	const type = document.getElementById('tmType').value;
	toggle('tmStopRow', type === '5');
	toggle('tmChannelSection', type === '5' || type === '3');
	toggle('tmRecordSection', type === '5');
	toggle('tmStandbySection', type === '4');
	toggle('tmMessageSection', type === '6');
	toggle('tmPluginSection', type === '8');
}

function toggle(id, show) {
	const el = document.getElementById(id);
	if (el) el.classList.toggle('webui-form-hidden', !show);
}

/* The day of the end goes with the start: the same day, or the next one when
   the end time is not later than the start time. A day set otherwise by hand
   keeps its distance from the start; one set while the start has no day stays
   as long as it is later than the start. */
let timerStopDays = null;	// that distance in days; null: the times give the day
let timerStopFirst = false;	// the end was given its day while the start had none

function formDay(id) {
	const value = document.getElementById(id).value;
	// empty while incomplete, and a year of 0002 while one is typed
	return value >= '2000' ? new Date(value + 'T12:00:00') : null;
}

function daysBetween(from, to) {
	return Math.round((to - from) / 86400000);
}

function stopDaysByTimes() {
	const day = document.getElementById('tmAlDate').value;
	const from = document.getElementById('tmAlTime').value, to = document.getElementById('tmStTime').value;
	if (to > from) return 0;
	// where the clock goes back, the lower time can be the later one
	return day && to && secondsOf(day, to, timerModalTimes.stop) > secondsOf(day, from, timerModalTimes.start) ? 0 : 1;
}

function stopDaySet() {
	const start = formDay('tmAlDate'), stop = formDay('tmStDate');
	if (!stop) return;
	const days = start ? daysBetween(start, stop) : 0;
	timerStopDays = days > stopDaysByTimes() ? days : null;
	timerStopFirst = !start;
}

function stopDayFollows() {
	const day = formDay('tmAlDate'), stop = formDay('tmStDate');
	if (!day) return;
	const least = stopDaysByTimes();
	if (timerStopFirst && stop && daysBetween(day, stop) >= least) return;
	timerStopFirst = false;
	day.setDate(day.getDate() + (timerStopDays === null ? least : timerStopDays));
	document.getElementById('tmStDate').value = webuiFormatDateInput(day);
}

function onRepeatChange() {
	const rep = document.getElementById('tmRepeat').value;
	toggle('tmWeekdaysRow', parseInt(rep) >= 256);
	toggle('tmRepcountRow', rep !== '0');
}

function options(select, items) {
	select.replaceChildren.apply(select, items);
}

// The bouquets of the list the box plays from, hidden and empty ones left out
async function loadBouquets() {
	const sel = document.getElementById('tmBouquet');
	if (!sel) return [];
	try {
		const r = await webuiV1('GET', '/bouquets');
		const bouquets = ((r && r.items) || []).filter(b =>
			!b.hidden && (currentMode === 'radio' ? b.radio_count : b.tv_count) > 0);
		options(sel, [webuiEl('option', {value: ''}, webuiL('timer.choose_bq', 'Choose bouquet...'))]
			.concat(bouquets.map(b => webuiEl('option', {value: String(b.id)}, b.name))));
		return bouquets;
	} catch (e) {
		options(sel, [webuiEl('option', {value: ''}, webuiL('msg.load_fail', 'Loading failed'))]);
		return [];
	}
}

async function onBouquetChange() {
	const bouquet = document.getElementById('tmBouquet').value;
	const sel = document.getElementById('tmChannel');
	if (!sel) return;
	if (!bouquet) {
		options(sel, [webuiEl('option', {value: ''}, webuiL('timer.choose_bq', 'Choose bouquet...'))]);
		return;
	}
	options(sel, [webuiEl('option', {value: ''}, webuiL('msg.loading', 'Loading...'))]);
	try {
		const channels = await webuiV1All('/channels', {mode: currentMode, bouquet: bouquet});
		options(sel, channels.length ? channels.map(ch => webuiEl('option', {value: ch.id}, ch.name))
			: [webuiEl('option', {value: ''}, webuiL('bq.no_channels', 'No channels found'))]);
	} catch (e) {
		options(sel, [webuiEl('option', {value: ''}, webuiL('msg.load_fail', 'Loading failed'))]);
	}
}

// The folders a recording can go to, from GET /api/v1/recordings/folders:
// the box's roots and what lies below them, those on a disc that is not
// attached left out. A list the box cut short says so, and any other
// folder can be typed in.
const REC_DIR_OTHER = ':other';	// never a path: those start with /
let cachedRecPartial = false;
async function loadRecordDirs(settings) {
	const sel = document.getElementById('tmRecDir');
	if (!sel) return;
	// A timer without a folder of its own records into the one the box is
	// set to when the recording starts; the default option names it.
	const dir = (await settings).network_nfs_recordingdir;
	// a function, so a "$" in the path is not read as a replacement pattern
	const defaultLabel = dir ? webuiL('tm.dir_default_at', 'Default ({dir})').replace('{dir}', () => dir)
		: webuiL('tm.dir_default', 'Default');
	if (sel.options[0] && sel.options[0].value === '') sel.options[0].textContent = defaultLabel;
	try {
		if (!cachedRecDirs) {
			const data = await webuiV1('GET', '/recordings/folders');
			cachedRecDirs = ((data && data.items) || []).filter(f => f.present).map(f => f.path);
			cachedRecPartial = !!(data && data.partial);
		}
		const items = [webuiEl('option', {value: ''}, defaultLabel)]
			.concat(cachedRecDirs.map(dir => webuiEl('option', {value: dir}, dir)));
		if (cachedRecPartial)
			items.push(webuiEl('option', {value: '', disabled: true}, '… ' + webuiL('tm.dir_cut', 'the box shortened this list')));
		items.push(webuiEl('option', {value: REC_DIR_OTHER}, webuiL('tm.dir_other', 'Other folder…')));
		options(sel, items);
		if (sel.dataset.want) offerDir(sel, sel.dataset.want);
	} catch (e) {
		// keep the default option
	}
	sel.dataset.last = sel.value;
}

// The box's recording settings by key, from GET /api/v1/settings/recording;
// empty when the box does not answer, so the form keeps its plain wording
async function loadRecordSettings() {
	const values = {};
	try {
		const data = await _webuiV1Read('/settings/recording');
		((data && data.items) || []).forEach(i => { values[i.id] = i.value; });
	} catch (e) {
		// no values: nothing is added to the form
	}
	return values;
}

// The minutes the recording margin adds before and after, beside its box
async function showRecordMargins(settings) {
	const values = await settings;
	const before = values.record_safety_time_before, after = values.record_safety_time_after;
	const el = document.getElementById('tmRecSafetyVals');
	if (!el || !before || !after) return;
	el.textContent = webuiL('tm.safety_minutes', '{before} / {after} min')
		.replace('{before}', before).replace('{after}', after);
	el.hidden = false;
}

// "Other folder": asks for a path on the box and offers it in the list
function onRecDirChange(sel) {
	if (sel.value !== REC_DIR_OTHER) {
		sel.dataset.last = sel.value;
		return;
	}
	const input = webuiEl('input', {type: 'text', value: sel.dataset.last || '/', attrs: {'aria-label': webuiL('tm.dir_ask', 'Folder on the box')}});
	const back = function() { sel.value = sel.dataset.last || ''; };
	webuiSheet({
		title: webuiL('tm.dir_ask', 'Folder on the box'),
		body: webuiEl('div', {}, input),
		actions: [
			{label: webuiL('msg.cancel', 'Cancel'), value: false},
			{label: webuiL('msg.ok', 'OK'), primary: true, onClick: function() {
				const dir = input.value.trim();
				if (dir.charAt(0) !== '/' || dir.indexOf('/../') >= 0 || /\/\.\.$/.test(dir)) {
					webuiShowToast(webuiL('tm.dir_bad', 'Give a whole path on the box, starting with /'), true);
					return false;
				}
				offerDir(sel, dir);
				sel.dataset.last = sel.value;
			}}
		],
		onClose: function() { if (sel.value === REC_DIR_OTHER) back(); }
	});
	input.focus();
}

// Selects a timer's own folder, adding it when the list does not hold it
// (a disc not attached now), so the form shows where the timer records
function offerDir(sel, dir) {
	const bare = d => d.replace(/\/+$/, '');
	const listed = Array.from(sel.options).find(o => o.value && bare(o.value) === bare(dir));
	if (listed) {
		sel.value = listed.value;
		return;
	}
	const other = Array.from(sel.options).find(o => o.value === REC_DIR_OTHER);
	sel.insertBefore(webuiEl('option', {value: dir}, dir), other || null);
	sel.value = dir;
}

// The time two fields name. Fields that still show the timer's time (was)
// give it back, to the second. Where the clock goes back they name two
// times, and the browser takes the first; the timer gets the one that lies
// on the same side as was.
function secondsOf(dateValue, timeValue, was) {
	const time = new Date(dateValue + 'T' + timeValue + ':00');
	if (was) {
		const old = new Date(was * 1000);
		if (webuiFormatDateInput(old) === dateValue && webuiFormatTime(old) === timeValue) return was;
		const same = new Date(time.getTime() + (old.getTimezoneOffset() - time.getTimezoneOffset()) * 60000);
		if (webuiFormatTime(same) === timeValue) return same.getTime() / 1000;
	}
	return time.getTime() / 1000;
}

// The repeat number of the form, and null for weekdays with no day ticked
function repeatValue() {
	const rep = parseInt(document.getElementById('tmRepeat').value) || 0;
	if (rep < 256 || document.getElementById('tmRepeat').selectedOptions[0].dataset.kept) return rep;
	let days = 0;
	document.querySelectorAll('input[name="tmWd"]:checked').forEach(cb => { days += parseInt(cb.value); });
	return days ? 256 + days : null;
}

/* What is missing, or what the box refused, said in the form: the text
   below the fields (announced), the field marked and focused. '' clears. */
function formSays(text, fieldId) {
	const box = document.getElementById('tmError');
	document.querySelectorAll('#timerModalBackdrop [aria-invalid]').forEach(el => el.removeAttribute('aria-invalid'));
	if (!box) return;
	box.textContent = text;
	box.hidden = !text;
	const field = fieldId && document.getElementById(fieldId);
	if (field) {
		field.setAttribute('aria-invalid', 'true');
		field.setAttribute('aria-describedby', 'tmError');
		field.focus();
	}
}

async function submitTimer() {
	const btn = document.getElementById('tmSubmitBtn');
	if (!btn) return;
	const type = document.getElementById('tmType').value;
	const alDate = document.getElementById('tmAlDate').value;
	const alTime = document.getElementById('tmAlTime').value;
	const stDate = document.getElementById('tmStDate').value;
	const stTime = document.getElementById('tmStTime').value;

	if (!alDate || !alTime) {
		formSays(webuiL('tm.need_start', 'Please set a start time'), !alDate ? 'tmAlDate' : 'tmAlTime');
		return;
	}
	const needsStop = type === '5';
	if (needsStop && (!stDate || !stTime)) {
		formSays(webuiL('tm.need_end', 'Please set an end time'), !stDate ? 'tmStDate' : 'tmStTime');
		return;
	}
	const needsChannel = type === '5' || type === '3';
	const channelId = document.getElementById('tmChannel') ? document.getElementById('tmChannel').value : '';
	if (!timerModalEditId && needsChannel && !channelId) {
		formSays(webuiL('tm.need_channel', 'Please pick a channel'), document.getElementById('tmBouquet').value ? 'tmChannel' : 'tmBouquet');
		return;
	}

	const repeat = repeatValue();
	if (repeat === null) {
		formSays(webuiL('tm.need_day', 'Please tick at least one day'), null);
		const first = document.querySelector('input[name="tmWd"]');
		if (first) first.focus();
		return;
	}
	formSays('');
	const repcount = parseInt(document.getElementById('tmRepcount').value) || 0;
	const body = {start: secondsOf(alDate, alTime, timerModalTimes.start), repeat: repeat, repeat_count: repeat ? repcount : 0};
	if (needsStop) body.stop = secondsOf(stDate, stTime, timerModalTimes.stop);

	if (!timerModalEditId) {
		body.kind = TYPE_KINDS[type];
		if (needsChannel) body.channel_id = channelId;
		if (type === '5') {
			const recDir = document.getElementById('tmRecDir').value;
			if (recDir.charAt(0) === '/') body.recording_dir = recDir;
			body.recording_safety = document.getElementById('tmRecSafety').checked;
			body.auto_adjust = document.getElementById('tmAutoAdjust').checked;
		} else if (type === '4') {
			body.standby_on = document.getElementById('tmStandbyOn').value === '1';
		} else if (type === '6') {
			body.title = document.getElementById('tmMessage').value || '';
		} else if (type === '8') {
			body.title = document.getElementById('tmPlugin').value || '';
		}
	}

	btn.disabled = true;
	btn.setAttribute('aria-busy', 'true');
	try {
		if (timerModalEditId)
			await webuiV1('PATCH', '/timers/' + encodeURIComponent(timerModalEditId), {body: body});
		else
			await webuiV1('POST', '/timers', {body: body});
		const changed = !!timerModalEditId;
		closeTimerModal();
		webuiShowToast(changed ? webuiL('tm.changed', 'Timer changed') : webuiL('tm.created', 'Timer created'));
		await loadTimers();
	} catch (e) {
		// the form stays as it was filled, and says why
		btn.disabled = false;
		btn.removeAttribute('aria-busy');
		if (!e.cancelled)
			formSays(webuiL('tm.save_fail', 'Saving failed') + ': ' + webuiErrText(e), null);
	}
}

function editTimer(timerId) {
	const timer = allTimers.find(t => t.id === timerId);
	if (!timer) {
		webuiShowToast(webuiL('tm.not_found', 'Timer not found'), true);
		return;
	}
	openTimerModal(timer);
}

// The form opened on a timer: what PATCH can change (times, repetition)
// stays open, the rest is shown and fixed. Another kind, channel or
// text is a new timer.
function populateEditData(timer) {
	const typeNum = typeNumber(timer);
	document.getElementById('tmType').value = String(typeNum === 9 ? 5 : typeNum);
	onTimerTypeChange();

	const start = new Date(timer.start * 1000);
	document.getElementById('tmAlDate').value = webuiFormatDateInput(start);
	document.getElementById('tmAlTime').value = webuiFormatTime(start);
	if (timer.stop) {
		const stop = new Date(timer.stop * 1000);
		document.getElementById('tmStDate').value = webuiFormatDateInput(stop);
		document.getElementById('tmStTime').value = webuiFormatTime(stop);
		stopDaySet();
	}

	const rep = timer.repeat || 0;
	const repSel = document.getElementById('tmRepeat');
	repSel.value = String(rep >= 256 ? 256 : rep);
	if (repSel.value === '') {
		// a repetition this form has no row for (set at the box): kept as
		// it is and named, rather than turned into "once"
		repSel.appendChild(webuiEl('option', {value: String(rep), data: {kept: '1'}}, '#' + rep));
		repSel.value = String(rep);
	}
	document.querySelectorAll('input[name="tmWd"]').forEach(cb => {
		cb.checked = rep >= 256 && (rep & parseInt(cb.value)) !== 0;
	});
	onRepeatChange();
	if (timer.repeat_count) document.getElementById('tmRepcount').value = String(timer.repeat_count);

	if (channelOf(timer)) selectChannelById(timer.channel_id);
	if (timer.recording_dir) {
		// the folders may be listed already, or arrive later
		const dirSel = document.getElementById('tmRecDir');
		dirSel.dataset.want = timer.recording_dir;
		offerDir(dirSel, timer.recording_dir);
	}
	if (timer.kind === 'remind') document.getElementById('tmMessage').value = timer.title || '';
	if (timer.kind === 'exec-plugin') document.getElementById('tmPlugin').value = timer.title || '';
	if (timer.kind === 'standby') document.getElementById('tmStandbyOn').value = timer.standby_on ? '1' : '0';

	document.querySelectorAll('#timerModalBackdrop [data-fixed]').forEach(el => { el.disabled = true; });
}

// The bouquet holding the channel, asked of the box
async function selectChannelById(channelId) {
	const shown = await loadBouquets();
	const holding = await webuiV1('GET', '/bouquets', {query: {holds: channelId}}).catch(() => null);
	const found = holding && (holding.items || []).find(x => shown.some(b => b.id === x.id));
	const cSel = document.getElementById('tmChannel');
	if (found) {
		document.getElementById('tmBouquet').value = String(found.id);
		await onBouquetChange();
		if (cSel) cSel.value = channelId;
		if (cSel && cSel.value === channelId) return;
	}
	if (cSel) options(cSel, [webuiEl('option', {value: channelId}, webuiNames[channelId] || channelId)]);
}
