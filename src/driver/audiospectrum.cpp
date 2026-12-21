/*
 * audiospectrum.cpp - the spectrum of a playback without video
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

#ifdef HAVE_CONFIG_H
#include <config.h>
#endif

#include <driver/audiospectrum.h>

#include <playback_hal.h>

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdlib>

CAudioSpectrum *CAudioSpectrum::getInstance()
{
	static CAudioSpectrum *instance = new CAudioSpectrum();
	return instance;
}

// up to 180 s of spectra ahead of what is heard (at 48 kHz)
CAudioSpectrum::CAudioSpectrum() : max_frames((size_t)(180 * 48000 / kHop) + 1), pending_pts(-1), rate(0)
{
	std::fill(level, level + kBands, 0.f);
}

void CAudioSpectrum::attach()
{
	reset();
#if HAVE_ARM_HARDWARE || HAVE_MIPS_HARDWARE
	cPlayback::SetPcmTap(tap);
#endif
}

void CAudioSpectrum::detach()
{
#if HAVE_ARM_HARDWARE || HAVE_MIPS_HARDWARE
	cPlayback::SetPcmTap(NULL);
#endif
	reset();
}

void CAudioSpectrum::tap(const uint8_t *data, uint32_t len, int64_t pts, int rate, int channels)
{
	if (channels > 0)
		getInstance()->push((const int16_t *)data, len / (2 * channels), channels, rate, pts);
}

void CAudioSpectrum::reset()
{
	std::lock_guard<std::mutex> l(m);
	frames.clear();
	order.clear();
	pending.clear();
	pending_pts = -1;
	std::fill(level, level + kBands, 0.f);
}

void CAudioSpectrum::push(const int16_t *data, size_t nframes, int channels, int _rate, int64_t pts)
{
	if (!data || !nframes || channels <= 0 || _rate <= 0)
		return;
	bool valid = pts >= 0 && pts < 0x200000000LL; // libeplayer3's INVALID_PTS_VALUE
	std::lock_guard<std::mutex> l(m);
	if (_rate != rate) {
		rate = _rate;
		pending.clear();
		pending_pts = -1;
	}
	if (valid) {
		// a gap or a jump: what waits belongs to another place
		int64_t expect = pending_pts + (int64_t)pending.size() * 90000 / rate;
		if (pending_pts < 0 || std::llabs(pts - expect) > 4500) {
			pending.clear();
			pending_pts = pts;
		}
	} else if (pending_pts < 0)
		return; // no time to put it at
	for (size_t f = 0; f < nframes; f++) {
		int s = 0;
		for (int c = 0; c < channels; c++)
			s += data[f * channels + c];
		pending.push_back((float)s / (32768.f * channels));
	}
	while (pending.size() >= (size_t)kFft) {
		float out[kBands];
		analyse(pending.data(), rate, out);
		Frame fr;
		for (int b = 0; b < kBands; b++)
			fr.b[b] = (uint8_t)std::lround(out[b]);
		int64_t mid = pending_pts + (int64_t)(kFft / 2) * 90000 / rate;
		if (frames.emplace(mid, fr).second)
			order.push_back(mid);
		else
			frames[mid] = fr;
		while (order.size() > max_frames) {
			frames.erase(order.front());
			order.pop_front();
		}
		pending.erase(pending.begin(), pending.begin() + kHop);
		pending_pts += (int64_t)kHop * 90000 / rate;
	}
}

void CAudioSpectrum::analyse(const float *mono, int _rate, float out[kBands])
{
	static std::vector<float> window;
	if (window.empty()) {
		window.resize(kFft);
		for (int i = 0; i < kFft; i++)
			window[i] = 0.5f - 0.5f * std::cos(2 * (float)M_PI * i / (kFft - 1));
	}
	std::vector<std::complex<float> > x(kFft);
	for (int i = 0; i < kFft; i++)
		x[i] = mono[i] * window[i];
	// iterative radix-2 FFT
	for (int i = 1, j = 0; i < kFft; i++) {
		int bit = kFft >> 1;
		for (; j & bit; bit >>= 1)
			j ^= bit;
		j ^= bit;
		if (i < j)
			std::swap(x[i], x[j]);
	}
	for (int len = 2; len <= kFft; len <<= 1) {
		std::complex<float> w(std::cos(-2 * (float)M_PI / len), std::sin(-2 * (float)M_PI / len));
		for (int i = 0; i < kFft; i += len) {
			std::complex<float> wn(1);
			for (int k = 0; k < len / 2; k++) {
				std::complex<float> u = x[i + k], v = x[i + k + len / 2] * wn;
				x[i + k] = u + v;
				x[i + k + len / 2] = u - v;
				wn *= w;
			}
		}
	}
	// log spaced bands; a full scale sine with the Hann window has a peak
	// of kFft/4 in its bin
	double lo = 40, hi = std::min(16000.0, _rate / 2.0);
	double binHz = (double)_rate / kFft;
	for (int b = 0; b < kBands; b++) {
		double f0 = lo * std::pow(hi / lo, (double)b / kBands), f1 = lo * std::pow(hi / lo, (double)(b + 1) / kBands);
		int k0 = std::max(1, (int)std::floor(f0 / binHz)), k1 = std::max(k0, (int)std::ceil(f1 / binHz) - 1);
		k1 = std::min(k1, kFft / 2 - 1);
		float peak = 0;
		for (int k = k0; k <= k1; k++)
			peak = std::max(peak, std::abs(x[k]));
		float db = 20 * std::log10(peak / (kFft / 4.f) + 1e-9f);
		out[b] = std::max(0.f, std::min(100.f, (db + 72) * 100 / 72));
	}
}

bool CAudioSpectrum::bands(int64_t pts, std::vector<int> &out)
{
	std::lock_guard<std::mutex> l(m);
	std::map<int64_t, Frame>::iterator it = frames.lower_bound(pts);
	std::map<int64_t, Frame>::iterator best = frames.end();
	if (it != frames.end())
		best = it;
	if (it != frames.begin() && (best == frames.end() || pts - std::prev(it)->first < best->first - pts))
		best = std::prev(it);
	if (best == frames.end() || std::llabs(best->first - pts) > 4500)
		return false;
	out.resize(kBands);
	for (int b = 0; b < kBands; b++) {
		// up at once, down slowly
		level[b] = std::max((float)best->second.b[b], level[b] - 4.f);
		out[b] = (int)std::lround(level[b]);
	}
	return true;
}
