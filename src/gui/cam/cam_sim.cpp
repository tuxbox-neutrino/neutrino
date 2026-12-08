/*
 * cam_sim.cpp - a stand-in for CI modules, for tests without a module
 *
 * Copyright (C) 2026 Thilo Graf
 *
 * License: GPL-2.0-or-later
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * Two CI slots whose modules are described by a scenario file. What they
 * send reaches the queue the way the messages of a real module do: a
 * CA_MESSAGE with its data block, as EVT_CA_MESSAGE, from a thread of its
 * own. The texts lie in their fields as a CA implementation leaves them,
 * with the bytes of the character table in front and null bytes inside
 * where the table has them.
 *
 * Environment:
 *   NEUTRINO_CAM_SIM=<file>      the scenario; without it there is no
 *                                stand-in
 *   NEUTRINO_CAM_SIM_CTL=<fifo>  commands while Neutrino runs
 *   NEUTRINO_CAM_SIM_LOG=<file>  what the host says to a module, what a
 *                                module sends and what the window of the
 *                                dialog does, each with its time. Of an
 *                                answer to an enquiry only the length.
 *
 * Scenario, one statement per line, '#' starts a comment:
 *   module <name>          the module of slot 0
 *   module2 <name>         the module of slot 1
 *   present <0|1>          slot 0 is taken at the start (default 1)
 *   present2 <0|1>         slot 1 is taken at the start (default 0)
 *   latency <ms>           how long a module takes to answer
 *   charset <table>        of the texts that follow: iso8859-9 (default),
 *                          iso8859-15 (named with three bytes), utf8,
 *                          utf16, raw (the bytes as written)
 *   enter <target>         what a module sends when its menu is entered
 *   reenter <target>       the same while its dialog is open
 *   hostclose <target>     what it sends when the host closes the dialog
 *   screen <id> <menu|list|enq>
 *     title, subtitle, bottom <text>
 *     item <text> [=> <target>]
 *     back <target>        the answer 0; default BACK
 *     any <target>         a list: every answer
 *     text <text>, blind <0|1>, len <n>, ok <target>, cancel <target>
 *                          an enquiry and where a full answer and any
 *                          other one lead
 * Both modules use the same screens. A text is UTF-8; \n is a line break
 * and \xNN a byte as it is.
 *
 * A target is one step or several joined by '+':
 *   <id>   that screen     CLOSE  the module ends its dialog
 *   BACK   one level up, at the top CLOSE
 *   SAME   the screen once more     NONE  nothing
 *
 * Commands, one per line; "@1 " in front means slot 1:
 *   inserted | removed | init_ok | init_failed
 *   show <target>          the module puts something up by itself
 *   close                  the module ends its dialog
 *   silent <0|1>           the module takes what it is told and sends
 *                          nothing
 *   latency <ms>
 *   key <code>             a key into the queue, by its code of the
 *                          input layer: in order with what the modules
 *                          send, which a key from a device is not
 *   mark <text>            a line in the log
 */

#ifdef HAVE_CONFIG_H
#include <config.h>
#endif

#ifdef ENABLE_TESTING

#include "cam_sim.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <map>
#include <string>
#include <vector>

#include <global.h>
#include <neutrino.h>
#include <mmi.h>
#include <ca_hal.h>
#include <driver/abstime.h>
#include <driver/rcinput.h>
#include <system/set_threadname.h>

#include "cam_dialog.h"

namespace
{

const int kSimSlots = 2;

enum Charset
{
	Iso8859_9,
	Iso8859_15,
	Utf8,
	Utf16,
	Raw
};

struct Item
{
	std::string text;	// the bytes the module sends
	std::string target;
};

struct Screen
{
	enum Type { Menu, List, Enquiry };

	std::string id;
	Type type;
	std::string title, subtitle, bottom;
	std::vector<Item> items;
	std::string back;
	std::string any;
	std::string text;
	int blind;
	int len;
	std::string ok, cancel;

	Screen() : type(Menu), blind(0), len(0) {}
};

struct Module
{
	std::string name;
	bool present;
	bool ready;		// set up: from here on it has its name
	bool silent;
	bool open;		// its dialog
	std::string current;
	std::vector<std::string> trail;	// the screens above the current one

	Module() : present(false), ready(false), silent(false), open(false) {}
};

struct Pending
{
	uint64_t due;
	CA_MESSAGE *msg;
	std::string what;
};

/* The next character of a text in UTF-8; '?' for what is none. */
unsigned nextChar(const std::string &in, size_t &i)
{
	const unsigned char c = in[i++];
	if (c < 0x80)
		return c;

	int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : -1;
	if (more < 0)
		return '?';

	unsigned cp = c & (0x3F >> more);
	while (more-- > 0)
	{
		if (i >= in.size() || ((unsigned char) in[i] & 0xC0) != 0x80)
			return '?';
		cp = (cp << 6) | ((unsigned char) in[i++] & 0x3F);
	}
	return cp;
}

/* A text of the scenario as the bytes a module sends for it. */
std::string encode(const std::string &in, Charset cs)
{
	std::string out;
	size_t i = 0;

	while (i < in.size())
	{
		if (in[i] == '\\' && i + 1 < in.size() && in[i + 1] == 'n')
		{
			if (cs == Utf8)
				out += "\xC2\x8A";
			else if (cs == Utf16)
				out += std::string("\x00\x8A", 2);
			else
				out += '\x8A';
			i += 2;
		}
		else if (in[i] == '\\' && i + 3 < in.size() && in[i + 1] == 'x'
			&& isxdigit((unsigned char) in[i + 2]) && isxdigit((unsigned char) in[i + 3]))
		{
			out += (char) strtol(in.substr(i + 2, 2).c_str(), NULL, 16);
			i += 4;
		}
		else if (cs == Raw || cs == Utf8)
			out += in[i++];
		else
		{
			const unsigned cp = nextChar(in, i);
			if (cs == Utf16)
			{
				const unsigned u = cp > 0xFFFF ? '?' : cp;
				out += (char) (u >> 8);
				out += (char) (u & 0xFF);
			}
			else if (cs == Iso8859_15 && cp == 0x20AC)
				out += '\xA4';
			else
				out += (char) (cp < 0x100 ? cp : '?');
		}
	}

	if (in.empty())
		return out;

	switch (cs)
	{
		case Iso8859_9:
			return "\x05" + out;
		case Iso8859_15:
			return std::string("\x10\x00\x0F", 3) + out;
		case Utf8:
			return "\x15" + out;
		case Utf16:
			return "\x11" + out;
		default:
			return out;
	}
}

/* Into a field the way a CA implementation fills it: as bytes, cut at the
   field with its last byte left null, a text in UTF-16 cut to whole
   characters. The field was nulled before. */
void put(char *dst, size_t size, const std::string &bytes)
{
	size_t n = bytes.size();
	if (n > size - 1)
	{
		n = size - 1;
		/* the byte of the table and an even number behind it */
		if ((unsigned char) bytes[0] == 0x11 && !(n & 1))
			n--;
	}
	memcpy(dst, bytes.data(), n);
}

std::string rest(const char *line, const char *key)
{
	const char *p = line + strlen(key);
	while (*p == ' ' || *p == '\t')
		p++;
	return p;
}

class CCamSim : public CCamPort
{
	public:
		CCamSim();

		bool start(const char *scenario);

		int slots(cammmi::SlotKind kind);
		bool present(cammmi::SlotId slot);
		std::string name(cammmi::SlotId slot);
		void enter(cammmi::SlotId slot);
		void answer(cammmi::SlotId slot, int entry);
		void input(cammmi::SlotId slot, const std::string &text);
		void inputCancel(cammmi::SlotId slot);
		void close(cammmi::SlotId slot);
		void windowEvent(const char *what, const std::string &title, int lines);

	protected:
		void resetModule(cammmi::SlotId slot);

	private:
		static void *senderThread(void *arg);
		static void *controlThread(void *arg);

		bool load(const char *path);
		void log(const char *fmt, ...) __attribute__((format(printf, 2, 3)));
		bool valid(cammmi::SlotId slot) const;
		CA_MESSAGE *newMessage(int nr, uint32_t id) const;
		void post(CA_MESSAGE *msg, const std::string &what);
		void schedule(CA_MESSAGE *msg, const std::string &what);
		void sendPlain(int nr, uint32_t id, const char *what);
		void sendScreen(int nr, const Screen &s);
		void sendClose(int nr);
		void go(int nr, const std::string &target, bool push);
		void leaveDialog(int nr);
		void onInput(cammmi::SlotId slot, int len);
		void sender();
		void control();
		void controlLine(const std::string &line);

		pthread_mutex_t lock_;
		pthread_cond_t wake_;
		Module modules_[kSimSlots];
		std::map<std::string, Screen> screens_;
		std::string first_screen_;
		std::string on_enter_;
		std::string on_reenter_;
		std::string on_close_;
		int latency_ms_;
		std::vector<Pending> pending_;
		uint64_t last_due_;
		std::string ctl_path_;
		FILE *log_;
		uint64_t t0_;
};

CCamSim::CCamSim()
{
	pthread_mutex_init(&lock_, NULL);
	pthread_cond_init(&wake_, NULL);
	modules_[0].name = "Simulated CI module";
	modules_[0].present = modules_[0].ready = true;
	modules_[1].name = "Second simulated CI module";
	latency_ms_ = 150;
	last_due_ = 0;
	log_ = NULL;
	t0_ = time_monotonic_ms();
}

void CCamSim::log(const char *fmt, ...)
{
	if (!log_)
		return;

	const uint64_t t = time_monotonic_ms() - t0_;
	fprintf(log_, "t=%llu.%03llu ", (unsigned long long) (t / 1000), (unsigned long long) (t % 1000));
	va_list ap;
	va_start(ap, fmt);
	vfprintf(log_, fmt, ap);
	va_end(ap);
	fputc('\n', log_);
	fflush(log_);
}

bool CCamSim::load(const char *path)
{
	FILE *f = fopen(path, "r");
	if (!f)
	{
		fprintf(stderr, "[cam-sim] cannot read scenario %s: %s\n", path, strerror(errno));
		return false;
	}

	char buf[1024];
	Screen *s = NULL;
	Charset cs = Iso8859_9;

	while (fgets(buf, sizeof(buf), f))
	{
		buf[strcspn(buf, "\r\n")] = 0;
		const char *l = buf;
		while (*l == ' ' || *l == '\t')
			l++;
		if (!*l || *l == '#')
			continue;

		char key[32] = "";
		sscanf(l, "%31s", key);
		const std::string val = rest(l, key);

		if (!strcmp(key, "module"))
			modules_[0].name = val;
		else if (!strcmp(key, "module2"))
			modules_[1].name = val;
		else if (!strcmp(key, "present"))
			modules_[0].present = modules_[0].ready = atoi(val.c_str()) != 0;
		else if (!strcmp(key, "present2"))
			modules_[1].present = modules_[1].ready = atoi(val.c_str()) != 0;
		else if (!strcmp(key, "latency"))
			latency_ms_ = std::max(0, atoi(val.c_str()));
		else if (!strcmp(key, "charset"))
		{
			if (val == "iso8859-9")
				cs = Iso8859_9;
			else if (val == "iso8859-15")
				cs = Iso8859_15;
			else if (val == "utf8")
				cs = Utf8;
			else if (val == "utf16")
				cs = Utf16;
			else if (val == "raw")
				cs = Raw;
			else
				fprintf(stderr, "[cam-sim] unknown charset: %s\n", val.c_str());
		}
		else if (!strcmp(key, "enter"))
			on_enter_ = val;
		else if (!strcmp(key, "reenter"))
			on_reenter_ = val;
		else if (!strcmp(key, "hostclose"))
			on_close_ = val;
		else if (!strcmp(key, "screen"))
		{
			char id[64] = "", type[16] = "menu";
			sscanf(val.c_str(), "%63s %15s", id, type);
			s = &screens_[id];
			s->id = id;
			s->type = !strcmp(type, "list") ? Screen::List : !strcmp(type, "enq") ? Screen::Enquiry : Screen::Menu;
			if (first_screen_.empty())
				first_screen_ = id;
		}
		else if (!s)
			fprintf(stderr, "[cam-sim] line outside a screen: %s\n", l);
		else if (!strcmp(key, "title"))
			s->title = encode(val, cs);
		else if (!strcmp(key, "subtitle"))
			s->subtitle = encode(val, cs);
		else if (!strcmp(key, "bottom"))
			s->bottom = encode(val, cs);
		else if (!strcmp(key, "item"))
		{
			Item it;
			const size_t arrow = val.rfind(" => ");
			it.text = encode(arrow == std::string::npos ? val : val.substr(0, arrow), cs);
			it.target = arrow == std::string::npos ? "" : val.substr(arrow + 4);
			s->items.push_back(it);
		}
		else if (!strcmp(key, "back"))
			s->back = val;
		else if (!strcmp(key, "any"))
			s->any = val;
		else if (!strcmp(key, "text"))
			s->text = encode(val, cs);
		else if (!strcmp(key, "blind"))
			s->blind = atoi(val.c_str());
		else if (!strcmp(key, "len"))
			s->len = atoi(val.c_str());
		else if (!strcmp(key, "ok"))
			s->ok = val;
		else if (!strcmp(key, "cancel"))
			s->cancel = val;
		else
			fprintf(stderr, "[cam-sim] unknown statement: %s\n", l);
	}
	fclose(f);

	if (on_enter_.empty())
		on_enter_ = first_screen_;
	if (on_reenter_.empty())
		on_reenter_ = on_enter_;
	return !first_screen_.empty();
}

bool CCamSim::start(const char *scenario)
{
	const char *lp = getenv("NEUTRINO_CAM_SIM_LOG");
	if (lp && *lp)
		log_ = fopen(lp, "w");

	const bool loaded = load(scenario);
	log("sim scenario %s %s, modules '%s' and '%s', %u screens", scenario, loaded ? "loaded" : "FAILED",
		modules_[0].name.c_str(), modules_[1].name.c_str(), (unsigned) screens_.size());
	if (!loaded)
	{
		if (log_)
			fclose(log_);
		log_ = NULL;
		return false;
	}

	pthread_t t;
	if (pthread_create(&t, NULL, senderThread, this) == 0)
		pthread_detach(t);

	const char *ctl = getenv("NEUTRINO_CAM_SIM_CTL");
	if (ctl && *ctl)
	{
		ctl_path_ = ctl;
		mkfifo(ctl, 0600);
		if (pthread_create(&t, NULL, controlThread, this) == 0)
			pthread_detach(t);
	}
	return true;
}

bool CCamSim::valid(cammmi::SlotId slot) const
{
	return slot.kind == cammmi::CI && slot.nr >= 0 && slot.nr < kSimSlots;
}

/* Allocated the way the dialog releases it. */
CA_MESSAGE *CCamSim::newMessage(int nr, uint32_t id) const
{
#if HAVE_CST_HARDWARE
	CA_MESSAGE *m = new CA_MESSAGE;
#else
	CA_MESSAGE *m = (CA_MESSAGE *) malloc(sizeof(CA_MESSAGE));
#endif
	memset(m, 0, sizeof(CA_MESSAGE));
	m->MsgId = id;
	m->SlotType = CA_SLOT_TYPE_CI;
	m->Slot = nr;
	return m;
}

void CCamSim::post(CA_MESSAGE *msg, const std::string &what)
{
	if (g_RCInput && g_RCInput->postMsg(NeutrinoMessages::EVT_CA_MESSAGE, (neutrino_msg_data_t) msg))
	{
		log("sim send %s", what.c_str());
		return;
	}
	log("sim drop %s (no queue takes it)", what.c_str());
	CCamDialog::discard((neutrino_msg_data_t) msg);
}

/* Messages keep the order they were decided in. Without a latency and
   with nothing waiting a message goes out at once, in the thread that
   decided it. */
void CCamSim::schedule(CA_MESSAGE *msg, const std::string &what)
{
	if (latency_ms_ == 0 && pending_.empty())
	{
		post(msg, what);
		return;
	}

	Pending p;
	p.due = time_monotonic_ms() + latency_ms_;
	if (p.due <= last_due_)
		p.due = last_due_ + 1;
	last_due_ = p.due;
	p.msg = msg;
	p.what = what;
	pending_.push_back(p);
	pthread_cond_broadcast(&wake_);
}

void CCamSim::sendPlain(int nr, uint32_t id, const char *what)
{
	char buf[64];
	snprintf(buf, sizeof(buf), "%s slot=%d", what, nr);
	schedule(newMessage(nr, id), buf);
}

void CCamSim::sendScreen(int nr, const Screen &s)
{
	char where[96];
	snprintf(where, sizeof(where), " slot=%d screen=%s", nr, s.id.c_str());

	if (s.type == Screen::Enquiry)
	{
		MMI_ENQUIRY_INFO *e = (MMI_ENQUIRY_INFO *) calloc(1, sizeof(MMI_ENQUIRY_INFO));
#if !HAVE_CST_HARDWARE
		/* libcoolstream's structures carry no slot */
		e->slot = nr;
#endif
		e->blind = s.blind;
		e->answerlen = s.len;
		put(e->enquiryText, sizeof(e->enquiryText), s.text);

		CA_MESSAGE *m = newMessage(nr, CA_MESSAGE_MSG_MMI_REQ_INPUT);
		m->Flags = CA_MESSAGE_HAS_PARAM1_DATA;
		m->Msg.Data[0] = (uint8_t *) e;
		schedule(m, std::string("MMI_REQ_INPUT") + where);
		return;
	}

	MMI_MENU_LIST_INFO *l = (MMI_MENU_LIST_INFO *) calloc(1, sizeof(MMI_MENU_LIST_INFO));
#if !HAVE_CST_HARDWARE
	l->slot = nr;
#endif
	put(l->title, sizeof(l->title), s.title);
	put(l->subtitle, sizeof(l->subtitle), s.subtitle);
	put(l->bottom, sizeof(l->bottom), s.bottom);
	const size_t n = std::min(s.items.size(), (size_t) MAX_MMI_ITEMS);
	for (size_t i = 0; i < n; i++)
		put(l->choice_item[i], sizeof(l->choice_item[i]), s.items[i].text);
	l->choice_nb = (int) n;

	const bool menu = s.type == Screen::Menu;
	CA_MESSAGE *m = newMessage(nr, menu ? CA_MESSAGE_MSG_MMI_MENU : CA_MESSAGE_MSG_MMI_LIST);
	m->Flags = CA_MESSAGE_HAS_PARAM1_DATA;
	m->Msg.Data[0] = (uint8_t *) l;
	schedule(m, std::string(menu ? "MMI_MENU" : "MMI_LIST") + where);
}

void CCamSim::leaveDialog(int nr)
{
	Module &m = modules_[nr];
	m.open = false;
	m.current.clear();
	m.trail.clear();
}

void CCamSim::sendClose(int nr)
{
	leaveDialog(nr);
	sendPlain(nr, CA_MESSAGE_MSG_MMI_CLOSE, "MMI_CLOSE");
}

/* push: the screen left behind stays as the level above. */
void CCamSim::go(int nr, const std::string &target, bool push)
{
	Module &m = modules_[nr];
	size_t start = 0;

	while (start <= target.size())
	{
		const size_t plus = target.find('+', start);
		const std::string step = target.substr(start, plus == std::string::npos ? std::string::npos : plus - start);
		start = plus == std::string::npos ? target.size() + 1 : plus + 1;

		if (step.empty() || step == "NONE")
			continue;

		if (step == "CLOSE")
			sendClose(nr);
		else if (step == "SAME")
		{
			if (screens_.count(m.current))
				sendScreen(nr, screens_[m.current]);
		}
		else if (step == "BACK")
		{
			if (m.trail.empty())
				sendClose(nr);
			else
			{
				m.current = m.trail.back();
				m.trail.pop_back();
				sendScreen(nr, screens_[m.current]);
			}
		}
		else if (screens_.count(step))
		{
			if (push && !m.current.empty() && m.current != step)
				m.trail.push_back(m.current);
			m.current = step;
			m.open = true;
			sendScreen(nr, screens_[step]);
		}
		else
			log("sim unknown target '%s'", step.c_str());
	}
}

void *CCamSim::senderThread(void *arg)
{
	set_threadname("n:camsim");
	((CCamSim *) arg)->sender();
	return NULL;
}

void CCamSim::sender()
{
	pthread_mutex_lock(&lock_);
	for (;;)
	{
		if (pending_.empty())
		{
			pthread_cond_wait(&wake_, &lock_);
			continue;
		}

		size_t best = 0;
		for (size_t i = 1; i < pending_.size(); i++)
			if (pending_[i].due < pending_[best].due)
				best = i;

		const uint64_t now = time_monotonic_ms();
		if (pending_[best].due > now)
		{
			const uint64_t wait = pending_[best].due - now;
			pthread_mutex_unlock(&lock_);
			usleep(wait > 20 ? 20000 : wait * 1000);
			pthread_mutex_lock(&lock_);
			continue;
		}

		const Pending p = pending_[best];
		pending_.erase(pending_.begin() + best);
		post(p.msg, p.what);
	}
}

void *CCamSim::controlThread(void *arg)
{
	set_threadname("n:camsimctl");
	((CCamSim *) arg)->control();
	return NULL;
}

void CCamSim::control()
{
	/* read and write: the FIFO then always has a writer, so a line never
	   ends in end of file here, and always a reader, so who writes a
	   command never blocks */
	const int fd = open(ctl_path_.c_str(), O_RDWR | O_CLOEXEC);
	FILE *f = fd < 0 ? NULL : fdopen(fd, "r");
	if (!f)
	{
		pthread_mutex_lock(&lock_);
		log("ctl cannot open %s: %s", ctl_path_.c_str(), strerror(errno));
		pthread_mutex_unlock(&lock_);
		if (fd >= 0)
			::close(fd);
		return;
	}

	char buf[512];
	while (fgets(buf, sizeof(buf), f))
	{
		buf[strcspn(buf, "\r\n")] = 0;
		if (buf[0])
			controlLine(buf);
	}
	fclose(f);
}

void CCamSim::controlLine(const std::string &line)
{
	int nr = 0;
	const char *l = line.c_str();
	if (l[0] == '@' && l[1] >= '0' && l[1] < '0' + kSimSlots && l[2] == ' ')
	{
		nr = l[1] - '0';
		l += 3;
	}

	char cmd[64] = "", arg[256] = "";
	sscanf(l, "%63s %255[^\n]", cmd, arg);

	pthread_mutex_lock(&lock_);
	log("ctl %s", line.c_str());
	Module &m = modules_[nr];

	if (!strcmp(cmd, "inserted"))
	{
		m.present = true;
		m.ready = false;
		sendPlain(nr, CA_MESSAGE_MSG_INSERTED, "INSERTED");
	}
	else if (!strcmp(cmd, "removed"))
	{
		m.present = m.ready = false;
		leaveDialog(nr);
		sendPlain(nr, CA_MESSAGE_MSG_REMOVED, "REMOVED");
	}
	else if (!strcmp(cmd, "init_ok"))
	{
		m.ready = m.present;
		sendPlain(nr, CA_MESSAGE_MSG_INIT_OK, "INIT_OK");
	}
	else if (!strcmp(cmd, "init_failed"))
	{
		m.ready = false;
		sendPlain(nr, CA_MESSAGE_MSG_INIT_FAILED, "INIT_FAILED");
	}
	else if (!strcmp(cmd, "show"))
		go(nr, arg, true);
	else if (!strcmp(cmd, "close"))
		sendClose(nr);
	else if (!strcmp(cmd, "silent"))
		m.silent = atoi(arg) != 0;
	else if (!strcmp(cmd, "latency"))
		latency_ms_ = std::max(0, atoi(arg));
	else if (!strcmp(cmd, "key"))
	{
		const long code = strtol(arg, NULL, 0);
		if (code > 0 && code <= (long) CRCInput::RC_MaxRC && g_RCInput)
			g_RCInput->postMsg((neutrino_msg_t) code, 0);
		else
			log("ctl key not sent");
	}
	else if (strcmp(cmd, "mark") && cmd[0])
		log("ctl unknown command");

	pthread_mutex_unlock(&lock_);
}

int CCamSim::slots(cammmi::SlotKind kind)
{
	return kind == cammmi::CI ? kSimSlots : 0;
}

bool CCamSim::present(cammmi::SlotId slot)
{
	if (!valid(slot))
		return false;
	pthread_mutex_lock(&lock_);
	const bool is = modules_[slot.nr].present;
	pthread_mutex_unlock(&lock_);
	return is;
}

/* A module has its name when it is set up, not when it is plugged. */
std::string CCamSim::name(cammmi::SlotId slot)
{
	if (!valid(slot))
		return std::string();
	pthread_mutex_lock(&lock_);
	const Module &m = modules_[slot.nr];
	const std::string name = (m.present && m.ready) ? m.name : std::string();
	pthread_mutex_unlock(&lock_);
	return name;
}

void CCamSim::resetModule(cammmi::SlotId slot)
{
	if (!valid(slot))
		return;
	pthread_mutex_lock(&lock_);
	log("host ModuleReset slot=%d", slot.nr);
	leaveDialog(slot.nr);
	pthread_mutex_unlock(&lock_);
}

void CCamSim::enter(cammmi::SlotId slot)
{
	if (!valid(slot))
		return;
	pthread_mutex_lock(&lock_);
	Module &m = modules_[slot.nr];
	log("host MenuEnter slot=%d (mmi %s, screen '%s')", slot.nr, m.open ? "open" : "closed", m.current.c_str());
	if (m.present && !m.silent)
	{
		if (m.open)
			go(slot.nr, on_reenter_, false);
		else
		{
			leaveDialog(slot.nr);
			go(slot.nr, on_enter_, false);
		}
	}
	pthread_mutex_unlock(&lock_);
}

void CCamSim::answer(cammmi::SlotId slot, int entry)
{
	if (!valid(slot))
		return;
	pthread_mutex_lock(&lock_);
	Module &m = modules_[slot.nr];
	log("host MenuAnswer slot=%d choice=%d (screen '%s')", slot.nr, entry, m.current.c_str());
	if (m.silent)
		;
	else if (m.open && screens_.count(m.current))
	{
		const Screen &s = screens_[m.current];
		if (s.type == Screen::List && !s.any.empty())
			go(slot.nr, s.any, false);
		else if (entry <= 0 || s.type == Screen::List)
			go(slot.nr, s.back.empty() ? "BACK" : s.back, false);
		else if (entry <= (int) s.items.size())
			go(slot.nr, s.items[entry - 1].target.empty() ? "SAME" : s.items[entry - 1].target, true);
		else
			log("sim answer out of range");
	}
	else
		log("sim answer without an open screen");
	pthread_mutex_unlock(&lock_);
}

void CCamSim::onInput(cammmi::SlotId slot, int len)
{
	if (!valid(slot))
		return;
	pthread_mutex_lock(&lock_);
	Module &m = modules_[slot.nr];
	log("host InputAnswer slot=%d len=%d (screen '%s')", slot.nr, len, m.current.c_str());
	if (m.silent)
		;
	else if (m.open && screens_.count(m.current) && screens_[m.current].type == Screen::Enquiry)
	{
		const Screen &s = screens_[m.current];
		/* an enquiry that names no length takes an answer of any */
		if (len > 0 && (len == s.len || s.len == cammmi::kLengthUnknown))
			go(slot.nr, s.ok.empty() ? "BACK" : s.ok, false);
		else
			go(slot.nr, s.cancel.empty() ? "BACK" : s.cancel, false);
	}
	else
		log("sim input without an open enquiry");
	pthread_mutex_unlock(&lock_);
}

void CCamSim::input(cammmi::SlotId slot, const std::string &text)
{
	onInput(slot, (int) text.length());
}

void CCamSim::inputCancel(cammmi::SlotId slot)
{
	onInput(slot, 0);
}

void CCamSim::close(cammmi::SlotId slot)
{
	if (!valid(slot))
		return;
	pthread_mutex_lock(&lock_);
	Module &m = modules_[slot.nr];
	log("host MenuClose slot=%d (mmi %s, screen '%s')", slot.nr, m.open ? "open" : "closed", m.current.c_str());
	if (m.open)
	{
		leaveDialog(slot.nr);
		if (!m.silent)
			go(slot.nr, on_close_, false);
	}
	pthread_mutex_unlock(&lock_);
}

void CCamSim::windowEvent(const char *what, const std::string &title, int lines)
{
	pthread_mutex_lock(&lock_);
	if (title.empty() && !lines)
		log("win %s", what);
	else
		log("win %s title='%s' lines=%d", what, title.c_str(), lines);
	pthread_mutex_unlock(&lock_);
}

} // namespace

CCamPort *createCamSim()
{
	const char *scenario = getenv("NEUTRINO_CAM_SIM");
	if (!scenario || !*scenario)
		return NULL;

	CCamSim *sim = new CCamSim();
	if (!sim->start(scenario))
	{
		delete sim;
		return NULL;
	}
	return sim;
}

#endif // ENABLE_TESTING
