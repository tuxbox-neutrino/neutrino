# For the if statement on line <v> of the input that the extended
# expression <at> finds there (by default the first if of that line), finds
# its own else: behind the condition in parentheses comes the arm, a block
# in braces or one simple statement, then the word else and an opening
# brace. An else if, an else without braces, an arm that is a control or a
# labelled statement, or anything between the arm and the else means no
# own else. Parentheses, braces and words are read one character at a time
# across lines, so the input is a copy without literals and comments
# (strip-comments.awk with keepstrings=0); preprocessor lines are passed
# over.
#   awk -v v=<line> [-v at=<ERE>] [-v part=lines|arm|block|after] \
#       -f else-block.awk <file>
# part=lines, the default, prints "<else line> <line of its opening brace>
# <line of its closing brace>", or nothing without an own else. The other
# parts print the input line for line with all blanked but the arm (behind
# the condition up to the else), the block (inside its braces) or what follows
# its closing brace, and exit with status 1 without an own else.
function word(s, i,   w) {
	w = ""
	while (i <= length(s) && substr(s, i, 1) ~ /[[:alnum:]_]/) {
		w = w substr(s, i, 1)
		i++
	}
	return w
}
{ line[NR] = $0 }
NR < v || st == "done" { next }
/^[[:blank:]]*#/ { next }
{
	s = $0
	n = length(s)
	i = 1
	if (NR == v) {
		if (at == "")
			at = "(^|[^[:alnum:]_])if[[:blank:]]*[(]"
		if (!match(s, at)) {
			st = "done"
			next
		}
		# the parenthesis behind the if the expression found, whatever it
		# matched ahead of that if
		start = RSTART
		match(substr(s, start, RLENGTH), /if[[:blank:]]*[(]/)
		i = start + RSTART + RLENGTH - 2
		st = "condition"
		par = 0
	}
	for (; i <= n && st != "done"; i++) {
		c = substr(s, i, 1)
		if (st == "condition") {
			if (c == "(")
				par++
			else if (c == ")" && --par == 0) {
				st = "arm"
				al = NR
				ac = i
			}
		} else if (st == "arm") {
			if (c ~ /[[:blank:]]/)
				continue
			if (c == "{") {
				st = "armblock"
				dep = 1
			} else if (word(s, i) ~ /^(if|else|for|while|do|switch|case|default|try)$/)
				st = "done"
			else {
				st = "armstatement"
				par = 0
				dep = 0
				i--
			}
		} else if (st == "armblock") {
			if (c == "{")
				dep++
			else if (c == "}" && --dep == 0)
				st = "afterarm"
		} else if (st == "armstatement") {
			if (c == "(")
				par++
			else if (c == ")")
				par--
			else if (c == "{")
				dep++
			else if (c == "}")
				dep--
			else if (c == ";" && par == 0 && dep == 0)
				st = "afterarm"
			else if (c == ":" && par == 0 && dep == 0 && substr(s, i + 1, 1) != ":" && (i == 1 || substr(s, i - 1, 1) != ":"))
				st = "done"
		} else if (st == "afterarm") {
			if (c ~ /[[:blank:]]/)
				continue
			if (word(s, i) == "else") {
				el = NR
				ec = i
				i += 3
				st = "else"
			} else
				st = "done"
		} else if (st == "else") {
			if (c ~ /[[:blank:]]/)
				continue
			if (c == "{") {
				ol = NR
				oc = i
				dep = 1
				st = "block"
			} else
				st = "done"
		} else if (st == "block") {
			if (c == "{")
				dep++
			else if (c == "}" && --dep == 0) {
				cl = NR
				cc = i
				found = 1
				st = "done"
			}
		}
	}
}
END {
	if (part == "" || part == "lines") {
		if (found)
			print el, ol, cl
		exit 0
	}
	if (!found)
		exit 1
	if (part == "arm") {
		fl = al; fc = ac; tl = el; tc = ec
	} else if (part == "block") {
		fl = ol; fc = oc; tl = cl; tc = cc
	} else {
		fl = cl; fc = cc; tl = NR + 1; tc = 1
	}
	for (k = 1; k <= NR; k++) {
		t = ""
		if (k >= fl && k <= tl) {
			t = line[k]
			if (k == tl)
				t = substr(t, 1, tc - 1)
			if (k == fl)
				t = substr(t, fc + 1)
		}
		print t
	}
}
