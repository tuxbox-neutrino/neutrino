/*
	Based up Neutrino-GUI - Tuxbox-Project
	Copyright (C) 2001 by Steffen Hehn 'McClean'

	Shell window class, visualize of system events on gui screen.

	Implementation:
	Copyright (C) 2013 martii
	gitorious.org/neutrino-mp/martiis-neutrino-mp
	Copyright (C) 2015-2017 Stefan Seyfried

	License: GPL

	This program is free software; you can redistribute it and/or
	modify it under the terms of the GNU General Public
	License as published by the Free Software Foundation; either
	version 2 of the License, or (at your option) any later version.

	This program is distributed in the hope that it will be useful,
	but WITHOUT ANY WARRANTY; without even the implied warranty of
	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
	General Public License for more details.

	You should have received a copy of the GNU General Public License
	along with this program. If not, see <http://www.gnu.org/licenses/>.
*/

#ifdef HAVE_CONFIG_H
#include <config.h>
#endif


#include <gui/color.h>
#include "shellwindow.h"

#include <global.h>
#include <neutrino.h>
#include <sys/wait.h>
#include <driver/abstime.h>
#include <driver/framebuffer.h>
#include <driver/fontrenderer.h>
#include <gui/widget/textbox.h>
#include <stdio.h>
#include <poll.h>
#include <fcntl.h>
#include <errno.h>
#include <system/helpers.h>
#include <gui/widget/msgbox.h>
#include <system/debug.h>

CShellWindow::CShellWindow(const std::string &Command, const int Mode, int *Res, bool auto_exec)
{
	textBox 	= NULL;
	frameBuffer 	= CFrameBuffer::getInstance();

	setCommand(Command, Mode, Res, auto_exec);
}

void CShellWindow::setCommand(const std::string &Command, const int Mode, int* Res, bool auto_exec)
{
	command = Command;
	mode = Mode;
	res = Res;
	if (auto_exec)
		exec();
}

static int read_line(int fd, struct pollfd *fds, char *b, size_t sz)
{
	int ret;
	size_t i = 0;
	while ((ret = read(fd, b + i, 1)) > 0) {
		i++;
		if (b[i - 1] == '\n')
			break;
		if (i >= sz)
			break;
		fds->revents = 0;
		if (poll(fds, 1, 300) < 1)
			break;
	}
	b[i] = 0;
	return i;
}

static std::string lines2txt(std::list<std::string> &lines)
{
	std::string txt = "";
	for (std::list<std::string>::const_iterator it = lines.begin(), end = lines.end(); it != end; ++it) {
		txt += *it;
		txt += '\n';
	}
	return txt;
}

void CShellWindow::exec()
{
	std::string cmd;
	if (mode == 0){
		cmd = "PATH=/bin:/usr/bin:/usr/local/bin:/sbin:/usr/sbin:/usr/local/sbin ; export PATH ; " + command + " 2>/dev/null >&2";
		int r = my_system(cmd.c_str());
		if (res) {
			if (r == -1)
				*res = r;
			else
				*res = WEXITSTATUS(r);
			dprintf(DEBUG_NORMAL,  "[CShellWindow] [%s - %d]  Error! system returns: %d command: %s\n", __func__, __LINE__, *res, cmd.c_str());
		}
	}
	else {
		pid_t pid = 0;
		cmd = command + " 2>&1";
		int f = run_pty(pid, cmd.c_str());
		if (f < 0) {
			if (res)
				*res = -1;
			dprintf(DEBUG_NORMAL, "[CShellWindow] [%s:%d]  Error! run_pty errno: %d command: %s\n", __func__, __LINE__, errno, cmd.c_str());
			return;
		}

		CNeutrinoFonts::getInstance()->SetupShellFont();
		Font *font = g_ShellFont ? g_ShellFont : g_Font[SNeutrinoSettings::FONT_TYPE_MENU_INFO];
		int h_shell = frameBuffer->getScreenHeight();
		int w_shell = frameBuffer->getScreenWidth();
		unsigned int lines_max = h_shell / font->getHeight();
		std::list<std::string> lines;
		CBox textBoxPosition(frameBuffer->getScreenX(), frameBuffer->getScreenY(), w_shell, h_shell);
		if (textBox == NULL){
			textBox = new CTextBox(cmd.c_str(), font, CTextBox::BOTTOM, &textBoxPosition);
			textBox->enableSaveScreen(false);
		}
		struct pollfd fds;
		fds.fd = f;
		fds.events = POLLIN | POLLHUP | POLLERR;
		fcntl(fds.fd, F_SETFL, fcntl(fds.fd, F_GETFL, 0) | O_NONBLOCK);

		int64_t lastPaint = time_monotonic_ms();
		bool ok = true, nlseen = false, dirty = false, incomplete = false;
		char output[1024];
		std::string txt = "";
		std::string line = "";

		do {
			int64_t now;
			fds.revents = 0;
			int r = poll(&fds, 1, 300);
			if (r > 0) {
				if (fds.revents & POLLIN) {
					unsigned int lines_read = 0;
					while (read_line(f, &fds, output, sizeof(output)-1)) {
						char *outputp = output;
						dirty = true;

						for (int i = 0; output[i] && !nlseen; i++)
							switch (output[i]) {
								case '\b':
									if (outputp > output)
										outputp--;
									*outputp = 0;
									break;
								case '\r':
#if 0
									outputp = output;
#endif
									break;
								case '\n':
									lines_read++;
									nlseen = true;
									*outputp = 0;
									break;
								default:
									*outputp++ = output[i];
									break;
							}

						if (outputp < output + sizeof(output))
							*outputp = 0;
						line += std::string(output);
						if (incomplete)
							lines.pop_back();
						if (nlseen) {
							lines.push_back(line);
							line.clear();
							nlseen = false;
							incomplete = false;
						} else {
							lines.push_back(line);
							incomplete = true;
						}

						//callback for line handler
						std::string s_output = std::string((output));
						OnShellOutputLoop(&s_output, res, &ok);
						if (res)
							dprintf(DEBUG_NORMAL, "[CShellWindow] [%s:%d] res=%d ok=%d\n", __func__, __LINE__, *res, ok);
						else
							dprintf(DEBUG_NORMAL, "[CShellWindow] [%s:%d] res=NULL ok=%d\n", __func__, __LINE__, ok);

						now = time_monotonic_ms();
						if (lines.size() > lines_max)
							lines.pop_front();
						if (((lines_read >= lines_max) && (lastPaint + 100 < now)) || (lastPaint + 500 < now)) {
							txt = lines2txt(lines);
							textBox->setText(&txt, textBox->getWindowsPos().iWidth, false);
							if (!textBox->isPainted())
								if (mode & VERBOSE) textBox->paint();
							lines_read = 0;
							lastPaint = now;
							dirty = false;
						}
					}
				} else
					ok = false;
			} else if (r < 0)
				ok = false;

			now = time_monotonic_ms();
			if (!ok || (r < 1 && dirty && lastPaint + 500 < now)) {
				txt = lines2txt(lines);
				textBox->setText(&txt, textBox->getWindowsPos().iWidth, false);
				if (!textBox->isPainted())
					if (mode & VERBOSE) textBox->paint();
				lastPaint = now;
				dirty = false;
			}
		} while(ok);

		if (mode & VERBOSE) {
			txt = lines2txt(lines);
			txt += "\n... ready";
			shown_text = txt;
			textBox->setText(&txt, textBox->getWindowsPos().iWidth, false);
		}

		close(f);
		int s;
		errno = 0;
		int r = waitpid(pid, &s, 0);

		if (res){
			//if res value was generated inside signal, then use foreign res from signal instead own res value
			if (OnShellOutputLoop.empty()){
				if (r == -1)
					*res = errno;
				else
					*res = WEXITSTATUS(s);
			}
		}

		showResult();
	}
}

void CShellWindow::showResult()
{
	if (textBox){
		bool show_button = false;
		bool exit = false;

		if (mode & ACKNOWLEDGE){
			show_button = true;
		}
		else if (mode & ACKNOWLEDGE_EVENT){
			if (res && *res != 0){
				OnResultError(res);
				if (OnResultError.empty())
					DisplayErrorMessage("Error while execution of task. Please see window for details!");
				show_button = true;
			}else{
				OnResultOk(res);
				exit = true; //TODO: evaluate plausible statement
			}
		}

		if ((mode & VERBOSE)){
			int b_width = 150;
			int b_height = 35;
			int xpos = frameBuffer->getScreenX() + frameBuffer->getScreenWidth() - OFFSET_INNER_MID - b_width;
			int ypos = frameBuffer->getScreenY() + frameBuffer->getScreenHeight() - OFFSET_INNER_SMALL - b_height;
			CComponentsButton btn(xpos, ypos, b_width, b_height, LOCALE_MESSAGEBOX_BACK, NEUTRINO_ICON_BUTTON_OKAY, NULL, true, true);
			//btn.setColorBody(COL_MENUCONTENT_PLUS_0);
			if (show_button)
				btn.paint(false);

			neutrino_msg_t msg;
			neutrino_msg_data_t data;
			uint64_t timeoutEnd = CRCInput::calcTimeoutEnd(g_settings.timing[SNeutrinoSettings::TIMING_MENU]);

			if (!exit)
			{
				/* Everything above the key range belongs to the application: events
				   and the commands other parts queue for the main loop, which stands
				   still while a plugin runs. Waiting for the key must not swallow
				   them, and CNeutrinoApp::handleMsg is the only place that frees the
				   payload a message carries. Both sentinels are numerically above
				   RC_MaxRC and are taken out of the way first. */
				for (;;)
				{
					g_RCInput->getMsgAbsoluteTimeout(&msg, &data, &timeoutEnd);
					if (msg == CRCInput::RC_ok || CNeutrinoApp::getInstance()->backKey(msg) ||
					    msg == CRCInput::RC_timeout)
						break;
					if (msg == CRCInput::RC_nokey || msg <= CRCInput::RC_MaxRC)
						continue;
					const uint64_t t_app = time_monotonic_us();
					if (CNeutrinoApp::getInstance()->handleMsg(msg, data) & messages_return::cancel_all)
						break;
					/* The deadline is the window's: the time a dialog handleMsg
					   opened held the screen is given back, or the window could
					   close the moment that dialog does. */
					timeoutEnd += time_monotonic_us() - t_app;
					/* A timer tick touches nothing here. Anything else may have
					   opened a dialog: a menu does not save what lies under it and
					   erases its area when it hides, so the window and its button
					   are painted again in full, as the message box does. Text set
					   anew paints its background too; a button painted once paints
					   only its label again unless asked for all of it. */
					if (msg == NeutrinoMessages::EVT_TIMER)
						continue;
					textBox->setText(&shown_text, textBox->getWindowsPos().iWidth, true);
					if (show_button)
					{
						btn.forceRePaint();
						btn.paint(false);
					}
				}
			}
			textBox->hide();
		}
	}
}

CShellWindow::~CShellWindow()
{
	if (textBox)
		delete textBox;
	textBox = NULL;
}
