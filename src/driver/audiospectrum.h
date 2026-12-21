/*
 * audiospectrum.h - the spectrum of a playback without video
 *
 * Copyright (C) 2026 NI-Team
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
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
 */

/* The decoded PCM libeplayer3 hands over while sound alone plays (its PCM
   tap: what it decodes itself, FLAC, Vorbis, Opus, WAV; MP3, AAC, AC3 ...
   decoded once more only for this), analysed as it comes and kept by PTS,
   so the bands shown belong to the moment heard, not to the one written:
   the decoder's buffer runs far ahead, a whole MP3 is read at once.
   Taken from evo's player (backend/modules/player/spectrum.cpp). */

#ifndef __AUDIOSPECTRUM_H__
#define __AUDIOSPECTRUM_H__

#include <stddef.h>
#include <stdint.h>

#include <deque>
#include <map>
#include <mutex>
#include <vector>

class CAudioSpectrum
{
	public:
		static const int kBands = 32;
		static const int kFft = 2048;
		static const int kHop = 1024; // a spectrum every 1024 samples (~23 ms at 44.1 kHz)

		static CAudioSpectrum *getInstance();

		/* the PCM tap of the playback on (a new playback: what was kept is
		   forgotten) or off */
		void attach();
		void detach();

		/* the bands 0..100 (low to high, 40 Hz to 16 kHz, log spaced) at pts
		   (90 kHz), falling slowly (each call one step); false: none within
		   50 ms of it */
		bool bands(int64_t pts, std::vector<int> &out);

	private:
		CAudioSpectrum();

		/* interleaved S16 frames, pts (90 kHz) of the first */
		void push(const int16_t *data, size_t frames, int channels, int rate, int64_t pts);
		static void tap(const uint8_t *data, uint32_t len, int64_t pts, int rate, int channels);
		void reset();

		/* the bands of kFft mono samples, dB below full scale mapped to
		   0..100 (0: -72 dB or less), no smoothing */
		static void analyse(const float *mono, int rate, float out[kBands]);

		struct Frame
		{
			uint8_t b[kBands];
		};
		std::mutex m;
		size_t max_frames;
		std::map<int64_t, Frame> frames;	// by the pts of the window's middle
		std::deque<int64_t> order;		// pts in the order they came, for dropping
		std::vector<float> pending;		// mono samples not analysed yet
		int64_t pending_pts;			// pts of pending[0]
		int rate;
		float level[kBands];
};

#endif
