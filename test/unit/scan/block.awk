# Prints the block that opens at or after line <from> of the input, line for
# line up to the line whose brace closes it, with the text ahead of the opening
# brace and behind the closing one taken away. Braces are read one by one, and
# a closing brace ahead of the opening one belongs to what comes before; so the
# input is a copy without literals and comments (strip-comments.awk with
# keepstrings=0). Preprocessor lines inside the block are passed on as they
# are. Exit status 1 when the block does not close, and 2 when an arm of a
# preprocessor condition inside it closes a brace it did not open or leaves
# one open: the builds would not all open and close their blocks at the same
# braces, so the block printed may not be the one of every build.
#   awk -v from=<line> -f block.awk <file>
NR < from { next }
/^[[:blank:]]*#/ {
	if (opened) {
		# the depth each arm starts from, and has to end at
		if ($0 ~ /^[[:blank:]]*#[[:blank:]]*if/)
			entry[++p] = d
		else if ($0 ~ /^[[:blank:]]*#[[:blank:]]*(el(se|if)|endif)/ && p > 0) {
			if (d != entry[p])
				uneven = 1
			if ($0 ~ /^[[:blank:]]*#[[:blank:]]*endif/)
				p--
		}
	}
	print (opened ? $0 : "")
	next
}
{
	b = opened ? 1 : 0
	n = length($0)
	for (i = 1; i <= n; i++) {
		c = substr($0, i, 1)
		if (c == "{") {
			if (!opened) {
				opened = 1
				b = i
			}
			d++
		} else if (c == "}" && opened) {
			if (p > 0 && d - 1 < entry[p])
				uneven = 1
			if (--d == 0) {
				print substr($0, b, i - b + 1)
				closed = 1
				exit
			}
		}
	}
	print (b ? substr($0, b) : "")
}
END { exit (!closed ? 1 : (uneven ? 2 : 0)) }
