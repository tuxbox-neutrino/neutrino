#!/usr/bin/env python3
# render-icons.py - draws the OSD icons of data/icons out of vector sources
#
# Copyright (C) 2026 Thilo Graf
#
# License: GPL-2.0-or-later
#
# usage: render-icons.py [--only NAME ...] [--group DIR ...]
#        render-icons.py --sheet OUT.png [--only NAME ...] [--group DIR ...]
#        render-icons.py --vendor PHOSPHOR_ASSETS_DIR
#        render-icons.py --check [--base REF]
#
# icons.json lists every icon drawn here: the PNG it replaces (relative to
# data/icons), its size, a shape and the glyph or label on it. style.json
# holds colours and proportions. Glyphs are 256x256 SVGs in glyphs/; labels
# are turned into outlines from a TrueType font, so the result does not
# depend on the fonts installed on the host.
#
# The size of an icon is part of the layout: paintIcon() blits icons
# unscaled and many widgets measure them. A PNG without an alpha channel
# is drawn with black as its only transparent colour. So every icon keeps
# the size of the file it replaces and is written as 8-bit RGBA. --check
# verifies that, and the installed file names, against the install lists
# of data/icons and a base revision; it needs only the standard library.
# The base revision is the last commit before the drawn icons: "new",
# "retired" and "base_size" in icons.json describe the difference to it.
#
# Drawing needs Pillow, cairosvg and fontTools.

import argparse
import hashlib
import io
import json
import math
import re
import shutil
import struct
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ICONS = HERE.parent
REPO = ICONS.parent.parent
# the revision --check compares with unless --base names another one
BASE_REVISION = 'f6699368113b2df0ad3bb31a23174d2d3c418262'
VIEWBOX = 256.0


def fail(msg):
	sys.exit('render-icons: ' + msg)


def load(name):
	with open(HERE / name, encoding='utf-8') as f:
		return json.load(f)


def fmt(v):
	return ('%.3f' % v).rstrip('0').rstrip('.')


def num(v):
	"""Scale factors are small (about 0.006 for a label): keep six significant digits."""
	return '%.6g' % v


# ---- colours ---------------------------------------------------------

def rgb(c):
	c = c.lstrip('#')
	return tuple(int(c[i:i + 2], 16) for i in (0, 2, 4))


def hexc(t):
	return '#%02X%02X%02X' % tuple(max(0, min(255, round(v))) for v in t)


def mix(a, b, t):
	return hexc(tuple(x + (y - x) * t for x, y in zip(rgb(a), rgb(b))))


def luminance(c):
	def lin(v):
		v /= 255.0
		return v / 12.92 if v <= 0.04045 else ((v + 0.055) / 1.055) ** 2.4
	r, g, b = (lin(v) for v in rgb(c))
	return 0.2126 * r + 0.7152 * g + 0.0722 * b


def contrast(a, b):
	la, lb = sorted((luminance(a), luminance(b)), reverse=True)
	return (la + 0.05) / (lb + 0.05)


def theme_rgb(theme, prefix):
	"""Colour of a theme key; theme files store 0-100 percent per channel."""
	text = (ICONS.parent / 'themes' / (theme + '.theme')).read_text(encoding='utf-8')
	val = {}
	for ch in ('red', 'green', 'blue'):
		m = re.search(r'^%s_%s=(\d+)' % (prefix, ch), text, re.M)
		if not m:
			fail('%s.theme has no %s_%s' % (theme, prefix, ch))
		val[ch] = round(int(m.group(1)) * 255 / 100)
	return (val['red'], val['green'], val['blue'])


# ---- sources ---------------------------------------------------------

class Style:
	def __init__(self, data):
		self.palette = data['colors']
		self.shapes = data['shapes']
		self.font = HERE / data['font']

	def color(self, name):
		if name.startswith('#'):
			return name
		if name not in self.palette:
			fail('colour %r is not defined in style.json' % name)
		return self.palette[name]


class Font:
	def __init__(self, path):
		from fontTools.ttLib import TTFont
		self.font = TTFont(str(path))
		self.glyphs = self.font.getGlyphSet()
		self.cmap = self.font.getBestCmap()
		self.cap = self.outline('H')[1][3]

	def outline(self, text):
		from fontTools.pens.boundsPen import BoundsPen
		from fontTools.pens.svgPathPen import SVGPathPen
		from fontTools.pens.transformPen import TransformPen
		pen = SVGPathPen(self.glyphs)
		bounds = BoundsPen(self.glyphs)
		x = 0
		for ch in text:
			name = self.cmap.get(ord(ch))
			if name is None:
				fail('the label font has no glyph for %r' % ch)
			glyph = self.glyphs[name]
			glyph.draw(TransformPen(pen, (1, 0, 0, 1, x, 0)))
			glyph.draw(TransformPen(bounds, (1, 0, 0, 1, x, 0)))
			x += glyph.width
		return pen.getCommands(), bounds.bounds


def glyph_source(name):
	"""Weight and file name of a glyph: 'name' is a Phosphor glyph of the fill weight,
	'bold:name' of the bold one, 'custom:name' a drawing of our own."""
	weight, _, base = name.rpartition(':')
	weight = weight or 'fill'
	if weight == 'custom':
		return weight, base + '.svg'
	if weight not in ('fill', 'bold'):
		fail('glyph %s: weight must be fill, bold or custom' % name)
	return weight, '%s-%s.svg' % (base, weight)


def glyph_file(name):
	weight, file = glyph_source(name)
	return HERE / 'glyphs' / ('custom' if weight == 'custom' else 'phosphor') / file


def glyph_names(entry):
	for e in (entry, entry.get('sub') or {}):
		if 'glyph' in e:
			yield e['glyph']


# ---- drawing ---------------------------------------------------------

def rect(x, y, w, h, r, fill, stroke=None):
	s = ' stroke="%s" stroke-width="1"' % stroke if stroke else ''
	return ('<rect x="%s" y="%s" width="%s" height="%s" rx="%s" fill="%s"%s/>'
		% (fmt(x), fmt(y), fmt(w), fmt(h), fmt(r), fill, s))


def circle(cx, cy, r, fill):
	return '<circle cx="%s" cy="%s" r="%s" fill="%s"/>' % (fmt(cx), fmt(cy), fmt(r), fill)


class Drawer:
	def __init__(self, style):
		self.style = style
		self.font = Font(style.font)
		self.cache = {}
		self.defs = []

	def glyph(self, name, cx, cy, box, fill):
		if name not in self.cache:
			p = glyph_file(name)
			if not p.exists():
				fail('glyph %s is missing (%s); run --vendor first' % (name, p))
			svg = p.read_text(encoding='utf-8')
			m = re.search(r'<svg[^>]*viewBox="0 0 256 256"[^>]*>(.*)</svg>', svg, re.S)
			if not m:
				fail('%s is not a 256x256 SVG' % p)
			self.cache[name] = m.group(1)
		inner = self.cache[name].replace('currentColor', fill)
		return ('<g transform="translate(%s,%s) scale(%s)" fill="%s">%s</g>'
			% (fmt(cx - box / 2), fmt(cy - box / 2), num(box / VIEWBOX), fill, inner))

	def label(self, text, cx, cy, cap, fill, max_w):
		"""Text as outline, centred on its ink, made bolder by a stroke of its own colour."""
		d, (x0, y0, x1, y1) = self.font.outline(text)
		weight = cap * self.style.shapes['weight']
		s = cap / self.font.cap
		if (x1 - x0) * s + weight > max_w:
			s = (max_w - weight) / (x1 - x0)
		return ('<path transform="translate(%s,%s) scale(%s,%s)" d="%s" fill="%s" '
			'stroke="%s" stroke-width="%s" stroke-linejoin="round"/>'
			% (fmt(cx - (x0 + x1) / 2 * s), fmt(cy + (y0 + y1) / 2 * s), num(s), num(-s),
			d, fill, fill, fmt(weight / s)))

	def content(self, e, cx, cy, box, cap, fill, max_w):
		out = ''
		if 'glyph' in e:
			box *= e.get('scale', 1)
			out += self.glyph(e['glyph'], cx + e.get('dx', 0) * box, cy + e.get('dy', 0) * box, box, fill)
		if 'label' in e:
			out += self.label(e['label'], cx, cy, cap * e.get('scale', 1), fill, max_w)
		return out

	def fg(self, e, default='glyph'):
		return self.style.color(e.get('fg', default))

	def gradient(self, top, bottom):
		gid = 'g%d' % len(self.defs)
		self.defs.append('<linearGradient id="%s" x1="0" y1="0" x2="0" y2="1">'
			'<stop offset="0" stop-color="%s"/><stop offset="1" stop-color="%s"/>'
			'</linearGradient>' % (gid, top, bottom))
		return 'url(#%s)' % gid

	# A shape returns the SVG body for an icon of w x h pixels. Outlines that
	# must stay crisp sit on half-pixel coordinates.

	def shape_tile(self, e, w, h):
		p = self.style.shapes['tile']
		inset = 1 if min(w, h) < 40 else 2
		tw, th = w - 2 * inset, h - 2 * inset
		c = self.style.color(e['color'])
		fill = self.gradient(mix(c, '#FFFFFF', p['shade']), mix(c, '#000000', p['shade'] * 0.6))
		return (rect(inset, inset, tw, th, min(tw, th) * p['radius'], fill)
			+ self.content(e, w / 2, h / 2, min(tw, th) * p['glyph'], min(tw, th) * p['cap'],
				self.fg(e), tw - 4))

	def shape_keycap(self, e, w, h):
		p = self.style.shapes['keycap']
		c = self.style.color(e.get('color', 'keycap'))
		edge = self.style.color(e.get('edge', 'keycap_edge'))
		cap = p['cap_single'] if len(e.get('label', '')) == 1 else p['cap']
		return (rect(0.5, 0.5, w - 1, h - 1, min(w, h) * p['radius'], c, edge)
			+ self.content(e, w / 2, h / 2, h * p['glyph'], h * cap, self.fg(e), w - 5))

	def shape_chip(self, e, w, h):
		p = self.style.shapes['chip']
		c = self.style.color(e['color'])
		return rect(0.5, 0.5, w - 1, h - 1, min(w, h) * p['radius'], c, mix(c, '#000000', 0.3))

	def shape_pill(self, e, w, h):
		p = self.style.shapes['pill']
		c = self.style.color(e['color'])
		r = (h - 1) / 2 if p['round'] else min(w, h) * p['radius']
		return (rect(0.5, 0.5, w - 1, h - 1, r, c)
			+ self.content(e, w / 2, h / 2, h * p['glyph'], h * p['cap'], self.fg(e), w - h * 0.6))

	def shape_badge(self, e, w, h):
		p = self.style.shapes['badge']
		c = self.style.color(e['color'])
		return (rect(0.5, 0.5, w - 1, h - 1, min(w, h) * p['radius'], c)
			+ self.content(e, w / 2, h / 2, min(w, h) * p['glyph'], h * p['cap'], self.fg(e), w - min(h * 0.45, w * 0.25)))

	def shape_circle(self, e, w, h):
		p = self.style.shapes['circle']
		r = min(w, h) / 2 - (1 if min(w, h) < 40 else 2)
		body = circle(w / 2, h / 2, r, self.style.color(e['color']))
		if 'mark' in e:
			return body + self.mark(e['mark'], w / 2, h / 2, 2 * r, self.fg(e))
		return body + self.content(e, w / 2, h / 2, 2 * r * p['glyph'], 2 * r * p['cap'], self.fg(e), 2 * r)

	MARKS = {
		'tick': ((-0.27, 0.01), (-0.08, 0.20), (0.27, -0.17)),
		'cross': ((-0.19, -0.19), (0.19, 0.19), None, (-0.19, 0.19), (0.19, -0.19)),
		'bar': ((-0.26, 0), (0.26, 0)),
	}

	def mark(self, kind, cx, cy, d, fill):
		"""Tick, cross or bar as a stroke of at least 2 px; a glyph of this size would be thinner and blurred."""
		if kind not in self.MARKS:
			fail('unknown mark %s' % kind)
		path, move = '', True
		for pt in self.MARKS[kind]:
			if pt is None:
				move = True
				continue
			path += '%s%s %s' % ('M' if move else 'L', fmt(cx + pt[0] * d), fmt(cy + pt[1] * d))
			move = False
		return ('<path d="%s" stroke="%s" stroke-width="%s" stroke-linecap="round" stroke-linejoin="round" fill="none"/>'
			% (path, fill, fmt(max(2.0, d * 0.1))))

	def shape_toggle(self, e, w, h):
		p = self.style.shapes['toggle']
		on = e['state'] == 'on'
		muted = '_muted' if e.get('muted') else ''
		r = (h - 1) / 2 - p['gap']
		kx = w - 0.5 - p['gap'] - r if on else 0.5 + p['gap'] + r
		body = (rect(0.5, 0.5, w - 1, h - 1, (h - 1) / 2, self.style.color(('on' if on else 'off') + muted))
			+ circle(kx, h / 2, r, self.style.color('knob' + muted)))
		a, b = (0.5, kx - r) if on else (kx + r, w - 0.5)
		fg = self.style.color('text_muted') if muted else self.fg(e)
		body += self.label(e.get('label', 'ON' if on else 'OFF'), (a + b) / 2, h / 2, h * p['cap'], fg, b - a - 4)
		return body

	def shape_glyph(self, e, w, h):
		box = min(w, h) * e.get('scale', 1)
		return self.glyph(e['glyph'], w / 2 + e.get('dx', 0) * box, h / 2 + e.get('dy', 0) * box, box,
			self.style.color(e['color']))

	def shape_spinner(self, e, w, h):
		"""One frame of a loading ring: a faint track and an arc that turns by 1/frames per frame."""
		p = self.style.shapes['spinner']
		c = self.style.color(e['color'])
		sw = min(w, h) * p['stroke']
		r = min(w, h) / 2 - sw / 2 - 1
		cx, cy = w / 2, h / 2
		a0 = math.radians(-90 + 360 * e['frame'] / e['frames'])
		a1 = a0 + math.radians(p['arc'])
		return ('<circle cx="%s" cy="%s" r="%s" fill="none" stroke="%s" stroke-opacity="%s" stroke-width="%s"/>'
			'<path d="M%s %sA%s %s 0 %d 1 %s %s" fill="none" stroke="%s" stroke-width="%s" stroke-linecap="round"/>'
			% (fmt(cx), fmt(cy), fmt(r), self.style.color(p['track_color']), fmt(p['track']), fmt(sw),
			fmt(cx + r * math.cos(a0)), fmt(cy + r * math.sin(a0)), fmt(r), fmt(r), p['arc'] > 180,
			fmt(cx + r * math.cos(a1)), fmt(cy + r * math.sin(a1)), c, fmt(sw)))

	def shape_radar(self, e, w, h):
		"""One frame of the scan radar: a dark disc with faint range rings and a
		sweep with a fading tail that turns by 1/frames per frame."""
		p = self.style.shapes['radar']
		c = self.style.color(e['color'])
		cx, cy, r = w / 2, h / 2, min(w, h) / 2 - 1
		rs = r - p['ring'] / 2 - 0.5  # the sweep stays inside the rim
		a = math.radians(-90 + 360 * e['frame'] / e['frames'])

		def pt(ang):
			return fmt(cx + rs * math.cos(ang)), fmt(cy + rs * math.sin(ang))

		s = [circle(cx, cy, r, self.style.color(p['disc']))]
		for k in p['rings']:
			s.append('<circle cx="%s" cy="%s" r="%s" fill="none" stroke="%s" stroke-opacity="%s" stroke-width="1"/>'
				% (fmt(cx), fmt(cy), fmt(r * k), c, fmt(p['grid'])))
		s.append('<path d="M%s %sH%sM%s %sV%s" stroke="%s" stroke-opacity="%s" stroke-width="1"/>'
			% (fmt(cx - rs), fmt(cy), fmt(cx + rs), fmt(cx), fmt(cy - rs), fmt(cy + rs), c, fmt(p['cross'])))
		n, span = p['slices'], math.radians(p['tail'])
		for i in range(n):
			b0, b1 = a - span * (i + 1) / n, a - span * i / n
			s.append('<path d="M%s %sL%s %sA%s %s 0 0 1 %s %sZ" fill="%s" fill-opacity="%s"/>'
				% ((fmt(cx), fmt(cy)) + pt(b0) + (fmt(rs), fmt(rs)) + pt(b1) + (c, fmt(p['sweep'] * (1 - i / n)))))
		s.append('<path d="M%s %sL%s %s" stroke="%s" stroke-width="%s" stroke-linecap="round"/>'
			% ((fmt(cx), fmt(cy)) + pt(a) + (c, fmt(p['beam']))))
		s.append('<circle cx="%s" cy="%s" r="%s" fill="none" stroke="%s" stroke-width="%s"/>'
			% (fmt(cx), fmt(cy), fmt(r - p['ring'] / 2), c, fmt(p['ring'])))
		s.append(circle(cx, cy, p['dot'], c))
		return ''.join(s)

	def shape_knob(self, e, w, h):
		r = min(w, h) / 2 - 0.5
		return (circle(w / 2, h / 2, r, self.style.color(e.get('edge', 'knob_edge')))
			+ circle(w / 2, h / 2, r - 1, self.style.color(e.get('ring', 'knob_ring')))
			+ circle(w / 2, h / 2, r - 3, self.style.color(e['color'])))

	def shape_track(self, e, w, h):
		p = self.style.shapes['track']
		return rect(0, (h - p['height']) / 2, w, p['height'], 0, self.style.color(e['color']))

	def shape_warning(self, e, w, h):
		dark = self.style.color('dark')
		under = '<polygon points="%s,%s %s,%s %s,%s" fill="%s"/>' % (
			fmt(w / 2), fmt(h * 0.3), fmt(w * 0.22), fmt(h * 0.84), fmt(w * 0.78), fmt(h * 0.84), dark)
		return under + self.glyph('warning', w / 2, h / 2, min(w, h), self.style.color(e['color']))

	def shape_clock(self, e, w, h):
		"""Disc with two hands, for keys that act when held."""
		m, cx, cy = min(w, h), w / 2, h / 2
		hands = ('<path d="M%s %sV%sM%s %sH%s" stroke="%s" stroke-width="%s" stroke-linecap="round" fill="none"/>'
			% (fmt(cx), fmt(cy), fmt(cy - m * 0.3), fmt(cx), fmt(cy), fmt(cx + m * 0.24),
			self.style.color('dark'), fmt(m * 0.13)))
		return circle(cx, cy, m / 2 - 0.5, self.style.color(e['color'])) + hands

	def sub(self, e, w, h):
		"""Small round badge in the lower right corner, e.g. repeat modes."""
		s = e['sub']
		r = min(w, h) * 0.2
		cx, cy = w - r - 1.5, h - r - 1.5
		return (circle(cx, cy, r + 1.5, self.style.color('dark'))
			+ circle(cx, cy, r, self.style.color(s.get('color', 'glyph')))
			+ self.glyph(s['glyph'], cx, cy, 2 * r * 0.74, self.style.color(s.get('fg', e['color']))))

	def render(self, e):
		from PIL import Image
		import cairosvg
		w, h = e['size']
		self.defs = []
		shape = getattr(self, 'shape_' + e['shape'], None)
		if shape is None:
			fail('%s: unknown shape %s' % (e['file'], e['shape']))
		if 'mark' in e and (e['shape'] != 'circle' or 'glyph' in e or 'label' in e):
			fail('%s: mark needs shape circle and no glyph or label' % e['file'])
		body = shape(e, w, h)
		if 'sub' in e:
			body += self.sub(e, w, h)
		svg = ('<svg xmlns="http://www.w3.org/2000/svg" width="%d" height="%d" viewBox="0 0 %d %d">'
			'<defs>%s</defs>%s</svg>' % (w, h, w, h, ''.join(self.defs), body))
		png = cairosvg.svg2png(bytestring=svg.encode('utf-8'), output_width=w, output_height=h)
		im = Image.open(io.BytesIO(png)).convert('RGBA')
		if im.size != (w, h):
			fail('%s: rendered %dx%d instead of %dx%d' % (e['file'], im.width, im.height, w, h))
		return im

	def warn_contrast(self, e):
		bg = e.get('color')
		if e['shape'] in ('tile', 'circle', 'badge', 'pill', 'keycap') and bg and ('glyph' in e or 'label' in e or 'mark' in e):
			ratio = contrast(self.style.color(bg), self.fg(e))
			if ratio < 3.0:
				print('warning: %s: contrast %.1f:1 between %s and its symbol' % (e['file'], ratio, bg))


def write_png(im, path):
	buf = io.BytesIO()
	im.save(buf, 'PNG', optimize=True)
	path.write_bytes(buf.getvalue())


# ---- contact sheet ---------------------------------------------------

def shrink(im, dx, dy):
	"""Scale down like CPictureViewer::int_Resize: plain mean of r, g, b and a over inclusive boxes.

	Transparent pixels count with their black colour, so rims come out darker
	than with a filter that weights colour by alpha."""
	from PIL import Image
	ox, oy = im.size
	src = im.load()
	out = Image.new('RGBA', (dx, dy))
	dst = out.load()
	xa = [i * ox // dx for i in range(dx)]
	xb = [min((i + 1) * ox // dx, ox - 1) for i in range(dx)]
	for j in range(dy):
		ya, yb = j * oy // dy, min((j + 1) * oy // dy, oy - 1)
		for i in range(dx):
			acc, n = [0, 0, 0, 0], 0
			for y in range(ya, yb + 1):
				for x in range(xa[i], xb[i] + 1):
					for c, v in enumerate(src[x, y]):
						acc[c] += v
					n += 1
			dst[i, j] = tuple(v // n for v in acc)
	return out


def contact_sheet(entries, images, out, title):
	"""Icons on light and dark theme colours at 1:1 and shrunk as Neutrino does it, then enlarged."""
	from PIL import Image, ImageDraw, ImageFont
	font = ImageFont.truetype(str(ICONS.parent / 'fonts' / 'LiberationSans-Regular.ttf'), 12)
	bands = [('Neutrino-3.0 menu', theme_rgb('Neutrino-3.0', 'menu_Content')),
		('Crema menu', theme_rgb('Crema', 'menu_Content')),
		('Olive head', theme_rgb('Olive', 'menu_Head')),
		('black', (0, 0, 0))]
	small = [shrink(im, max(1, round(im.width * 0.75)), max(1, round(im.height * 0.75))) for im in images]
	factor = 4 if max(max(im.size) for im in images) <= 24 else 2
	zoom = [im.resize((im.width * factor, im.height * factor), Image.NEAREST) for im in images]
	limit, pad, gap, left = 1400, 8, 14, 130

	def wrap(widths, start):
		rows, cur, x = [], [], start
		for i, w in enumerate(widths):
			if cur and x + w > limit:
				rows.append(cur)
				cur, x = [], start
			cur.append(i)
			x += w
		return rows + [cur]

	chunks = wrap([im.width + s.width + 6 + gap for im, s in zip(images, small)], left)
	zrows = wrap([max(z.width, 90) + gap for z in zoom], pad)
	chunk_h = [max(images[i].height for i in c) + 2 * pad for c in chunks]
	zrow_h = [max(zoom[i].height for i in r) + 26 for r in zrows]
	glcd = [im for e, im in zip(entries, images) if e['file'].startswith('movieplayer/')]
	glcd_h = 140 if glcd else 0
	height = 34 + sum(h * len(bands) for h in chunk_h) + sum(zrow_h) + glcd_h
	sheet = Image.new('RGBA', (limit, height), (72, 76, 86, 255))
	d = ImageDraw.Draw(sheet)
	d.text((pad, 10), '%s   (1:1 | 75 %% as scaled by Neutrino, then %dx)' % (title, factor), fill=(255, 255, 255), font=font)
	y = 34
	for c, ch in zip(chunks, chunk_h):
		for name, bg in bands:
			d.rectangle([0, y, limit, y + ch - 1], fill=bg + (255,))
			d.text((pad, y + ch // 2 - 7), name, fill=(128, 128, 128), font=font)
			x = left
			for i in c:
				im, s = images[i], small[i]
				sheet.alpha_composite(im, (x, y + (ch - im.height) // 2))
				sheet.alpha_composite(s, (x + im.width + 6, y + (ch - s.height) // 2))
				x += im.width + s.width + 6 + gap
			y += ch
	bg = theme_rgb('Neutrino-3.0', 'menu_Content')
	for r, rh in zip(zrows, zrow_h):
		d.rectangle([0, y, limit, y + rh - 1], fill=bg + (255,))
		x = pad
		for i in r:
			sheet.alpha_composite(zoom[i], (x, y + 4))
			d.text((x, y + rh - 18), Path(entries[i]['file']).stem[:14], fill=(200, 200, 200), font=font)
			x += max(zoom[i].width, 90) + gap
		y += rh
	if glcd:
		d.rectangle([0, y, limit, y + glcd_h - 1], fill=(0, 0, 0, 255))
		d.text((pad, y + 6), 'GLCD (scaled)', fill=(128, 128, 128), font=font)
		x = left
		for im in glcd:
			for size in (120, 40):
				sheet.alpha_composite(im.resize((size, size), Image.BILINEAR), (x, y + (glcd_h - size) // 2))
				x += size + gap
	sheet.save(out)
	print('wrote', out, sheet.size)


# ---- check -----------------------------------------------------------

def git(*args):
	return subprocess.run(['git', '-C', str(REPO)] + list(args), check=True,
		capture_output=True).stdout


def git_file(ref, rel):
	try:
		return git('show', '%s:%s' % (ref, rel))
	except subprocess.CalledProcessError:
		return None


def png_header(data):
	if data is None or data[:8] != b'\x89PNG\r\n\x1a\n' or data[12:16] != b'IHDR':
		return None
	return struct.unpack('>IIBBBBB', data[16:29])  # w, h, depth, colour type, -, -, interlace


def install_lists(read):
	"""(source dir, install prefix, names) of every install list, in make install order.

	Names added under an Automake conditional count as installed: some
	configuration ships them."""
	out = []

	def walk(rel):
		text = read(rel + '/Makefile.am')
		if text is None:
			fail('missing %s/Makefile.am' % rel)
		text = text.replace('\\\n', ' ')
		m = re.search(r'^installdir\s*=\s*\$\(ICONSDIR\)(\S*)\s*$', text, re.M)
		names = [n for line in re.findall(r'^install_DATA\s*\+?=(.*)$', text, re.M)
			for n in line.split() if not n.startswith('$(')]
		if names and not m:
			fail('%s/Makefile.am: installdir is not $(ICONSDIR) or a folder below it' % rel)
		prefix = (m.group(1).strip('/') + '/') if m and m.group(1) else ''
		sub = re.search(r'^SUBDIRS\s*=(.*)$', text, re.M)
		subdirs = sub.group(1).split() if sub else []
		if '.' not in subdirs:
			# without an explicit '.', the directory itself comes after its SUBDIRS
			subdirs.append('.')
		for s in subdirs:
			if s != '.':
				walk(s if rel == '.' else rel + '/' + s)
			elif names:
				out.append((rel, prefix, names))

	walk('.')
	return out


def installed_map(lists):
	inst, dupes = {}, {}
	for rel, prefix, names in lists:
		for n in names:
			src = (n if rel == '.' else rel + '/' + n)
			if prefix + n in inst:
				dupes.setdefault(prefix + n, [inst[prefix + n]]).append(src)
			inst[prefix + n] = src
	return inst, dupes


def check(base):
	try:
		base = git('rev-parse', '--verify', '--quiet', base + '^{commit}').decode().strip()
	except subprocess.CalledProcessError:
		fail('--base %s is not a commit' % base)
	problems = []
	manifest = load('icons.json')
	entries = manifest['icons']

	def read_head(rel):
		p = ICONS / rel
		return p.read_text(encoding='utf-8') if p.exists() else None

	def read_base(rel):
		data = git_file(base, 'data/icons/%s' % rel.lstrip('./'))
		return data.decode('utf-8') if data is not None else None

	head_lists, base_lists = install_lists(read_head), install_lists(read_base)
	new = {e['file'] for e in entries if e.get('new')}
	retired = set(manifest.get('retired', []))

	def flat(lists):
		return [(rel, prefix, n, n if rel == '.' else rel + '/' + n) for rel, prefix, names in lists for n in names]
	head_flat, base_flat = flat(head_lists), flat(base_lists)
	# folders and install prefixes stay, also where every file is new or retired
	if [x[:2] for x in head_lists] != [x[:2] for x in base_lists]:
		problems.append('install folders or prefixes differ from %s' % base[:10])
	if [x for x in head_flat if x[3] not in new] != [x for x in base_flat if x[3] not in retired]:
		problems.append('install lists differ from %s beyond the new and retired files of icons.json' % base[:10])
	for src in sorted(retired):
		if src not in {x[3] for x in base_flat}:
			problems.append('retired but not installed in %s: %s' % (base[:10], src))
		if src in {x[3] for x in head_flat}:
			problems.append('retired but still installed: ' + src)
		if (ICONS / src).exists():
			problems.append('retired but still in the tree: ' + src)
	inst, dupes = installed_map(head_lists)
	allowed = manifest.get('duplicates', {})
	for name, srcs in sorted(dupes.items()):
		if allowed.get(name) != inst[name]:
			problems.append('%s is installed by %s; the last one wins: %s' % (name, ', '.join(srcs), inst[name]))
	for name in inst:
		if name.endswith('.svg') and name != 'tux.svg':
			problems.append('SVG in an install list hides PNG overrides: ' + name)
	shipped = set(inst.values())
	sources = {src for srcs in dupes.values() for src in srcs} | shipped
	listed = {e['file'] for e in entries}
	keep = set(manifest.get('keep', []))
	for src in sorted(sources):
		group = src.rsplit('/', 1)[0]
		if group in manifest['groups'] and src not in listed and src not in keep:
			problems.append('installed but neither drawn nor kept: ' + src)
	for src in sorted(keep - sources):
		problems.append('kept but not installed: ' + src)
	for src in sorted(keep & listed):
		problems.append('both drawn and kept: ' + src)
	for e in entries:
		f = e['file']
		if f not in shipped:
			problems.append('drawn but not installed (or shadowed): ' + f)
		head = png_header((ICONS / f).read_bytes() if (ICONS / f).exists() else None)
		old = png_header(git_file(base, 'data/icons/' + f))
		if head is None:
			problems.append('not a PNG: ' + f)
			continue
		w, h, depth, ctype, _, _, interlace = head
		if [w, h] != e['size']:
			problems.append('%s is %dx%d, icons.json says %dx%d' % (f, w, h, e['size'][0], e['size'][1]))
		if e.get('new'):
			if git_file(base, 'data/icons/' + f) is not None:
				problems.append('%s is marked new but exists in %s' % (f, base[:10]))
		else:
			want = tuple(e.get('base_size', e['size']))
			if old is None or old[:2] != want:
				problems.append('%s: %s has %s, icons.json expects %dx%d there' % (
					f, base, 'no such PNG' if old is None else '%dx%d' % old[:2], want[0], want[1]))
		if (depth, ctype, interlace) != (8, 6, 0):
			problems.append('%s is not 8-bit RGBA without interlace (depth %d, colour type %d, interlace %d)'
				% (f, depth, ctype, interlace))
	for src in sorted(sources - listed):
		cur = (ICONS / src).read_bytes() if (ICONS / src).exists() else None
		if cur != git_file(base, 'data/icons/' + src):
			problems.append('changed although not drawn here: ' + src)
	digest = hashlib.sha256()
	for e in entries:
		digest.update((ICONS / e['file']).read_bytes() if (ICONS / e['file']).exists() else b'')
	print('checked %d drawn icons against %s, %d installed names; drawn set sha256 %s'
		% (len(entries), base[:10], len(inst), digest.hexdigest()[:16]))
	for p in problems:
		print('FAIL: ' + p)
	return 1 if problems else 0


# ---- main ------------------------------------------------------------

def vendor(assets):
	used = {glyph_source(g) for e in load('icons.json')['icons'] for g in glyph_names(e)}
	used = {u for u in used if u[0] != 'custom'}
	used.add(glyph_source('warning'))
	dst = HERE / 'glyphs' / 'phosphor'
	dst.mkdir(parents=True, exist_ok=True)
	for weight, name in sorted(used):
		src = Path(assets) / weight / name
		if not src.exists():
			fail('no Phosphor glyph %s in %s' % (name, Path(assets) / weight))
		shutil.copyfile(src, dst / name)
	keep = {name for _, name in used}
	for p in dst.glob('*.svg'):
		if p.name not in keep:
			p.unlink()
	print('vendored %d glyphs' % len(used))


def main():
	ap = argparse.ArgumentParser(description='Draw the OSD icons listed in icons.json.')
	ap.add_argument('--only', nargs='+', metavar='NAME', help='icon names without .png')
	ap.add_argument('--group', nargs='+', metavar='DIR', help='icon folders, e.g. buttons')
	ap.add_argument('--sheet', metavar='OUT', help='write a contact sheet instead of the icons')
	ap.add_argument('--vendor', metavar='ASSETS', help='copy the used glyphs from a Phosphor assets folder')
	ap.add_argument('--check', action='store_true', help='verify the icons, do not draw')
	ap.add_argument('--base', default=BASE_REVISION, help='revision for --check (default: the last commit before the drawn icons)')
	args = ap.parse_args()
	if args.check:
		return check(args.base)
	if args.vendor:
		return vendor(args.vendor)
	entries = load('icons.json')['icons']
	if args.only:
		entries = [e for e in entries if Path(e['file']).stem in args.only]
	if args.group:
		entries = [e for e in entries if e['file'].rsplit('/', 1)[0] in args.group]
	if not entries:
		fail('no icon selected')
	style = Style(load('style.json'))
	drawer = Drawer(style)
	images = []
	for e in entries:
		drawer.warn_contrast(e)
		images.append(drawer.render(e))
	if args.sheet:
		contact_sheet(entries, images, args.sheet, ', '.join(sorted({Path(e['file']).parent.as_posix() for e in entries})))
		return 0
	for e, im in zip(entries, images):
		write_png(im, ICONS / e['file'])
	print('wrote %d icons' % len(entries))
	return 0


if __name__ == '__main__':
	sys.exit(main())
