# Exit status 0 when line <at> of a block printed line for line, its opening
# brace taken away (block.awk, or else-block.awk with part=block), is a
# statement of that block itself: not blank, at the first depth, and behind
# the start of the block or a line that ends a statement or a brace, so
# neither nested nor under a condition without braces. The lines ahead of it
# are read in every arm of the preprocessor conditions on the way, so it has
# to be such a statement in every build; the arm of a bare #if 0, which
# blank-if0.awk empties, runs in none, and arms that leave the braces at
# different depths make it none. Braces are counted, so the input is a copy
# without literals and comments (strip-comments.awk with keepstrings=0).
#   awk -v at=<line> -f direct.awk <file>
function count(s, c,   t) { t = s; return gsub(c, "", t) }
BEGIN { ok = 1 }
NR < at && /^[[:blank:]]*#[[:blank:]]*if/ {
	# the state on entry, and the depth and state each arm ends with
	p++
	entry[p] = ok
	depth[p] = d
	arms[p] = 1
	ended[p] = 0
	other[p] = 0
	dead[p] = $0 ~ /^[[:blank:]]*#[[:blank:]]*if[[:blank:]]+0[[:blank:]]*$/
	next
}
NR < at && /^[[:blank:]]*#[[:blank:]]*el(se|if)/ {
	if (p) {
		if (!dead[p]) {
			arms[p] = arms[p] && ok
			if (ended[p] && armdepth[p] != d)
				bad = 1
			ended[p] = 1
			armdepth[p] = d
		}
		dead[p] = 0
		ok = entry[p]
		d = depth[p]
		if ($0 ~ /^[[:blank:]]*#[[:blank:]]*else/)
			other[p] = 1
	}
	next
}
NR < at && /^[[:blank:]]*#[[:blank:]]*endif/ {
	if (p) {
		if (dead[p]) {
			# a bare #if 0 and no other arm: none of it runs
			ok = entry[p]
			d = depth[p]
		} else {
			if (ended[p] && armdepth[p] != d)
				bad = 1
			# without an #else, a build may take no arm at all
			if (!other[p] && depth[p] != d)
				bad = 1
			ok = arms[p] && ok && (other[p] || entry[p])
		}
		p--
	}
	next
}
NR < at && /^[[:blank:]]*#/ { next }
NR < at {
	d += count($0, "[{]") - count($0, "[}]")
	if ($0 !~ /^[[:blank:]]*$/)
		ok = $0 ~ /[;{}][[:blank:]]*$/
	next
}
NR == at {
	res = ok && !bad && d == 0 && $0 !~ /^[[:blank:]]*$/
	found = 1
	exit
}
END { exit ((found && res) ? 0 : 1) }
