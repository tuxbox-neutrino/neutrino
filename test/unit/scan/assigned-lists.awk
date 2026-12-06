# The channel lists a piece of code assigns, one name per line in the order
# found: every name that starts with TV, RADIO or All, ends in List and is
# the target of a plain assignment, written X =, ::X =, this->X = or
# (this)->X =. Not counted: a comparison (X ==), a member of another object
# (.X, ->X behind anything but the word this, K::X behind a name other than
# else, return, do, throw or case, or behind a closing >), a target behind
# * or & (what the list points to, or a declaration of a pointer or a
# reference) and a name inside a longer one.
#
# The input is code with comments, literals and #if 0 blocks blanked. It is
# read as one text, so an assignment split over two lines counts as well.
function isid(c) {
	return c ~ /[A-Za-z0-9_]/
}
BEGIN {
	split("else return do throw case", kw, " ")
	for (i in kw)
		keyword[kw[i]] = 1
}
{
	B = B $0 "\n"
}
END {
	o = 1
	while ((r = match(substr(B, o), /(TV|RADIO|All)[A-Za-z0-9_]*List/)) > 0) {
		k = o + r - 1
		len = RLENGTH
		o = k + len
		if ((k > 1 && isid(substr(B, k - 1, 1))) || isid(substr(B, k + len, 1)))
			continue
		if (substr(B, k + len) !~ /^[ \t\n]*=([^=]|$)/)
			continue
		p = substr(B, 1, k - 1)
		sub(/[ \t\n]*$/, "", p)
		if (p ~ /::$/) {
			p = substr(p, 1, length(p) - 2)
			sub(/[ \t\n]*$/, "", p)
			c = substr(p, length(p), 1)
			if (c == ">")
				continue
			if (isid(c)) {
				match(p, /[A-Za-z0-9_]+$/)
				if (!(substr(p, RSTART) in keyword))
					continue
			}
		} else if (p ~ /->$/) {
			p = substr(p, 1, length(p) - 2)
			sub(/[ \t\n]*$/, "", p)
			if (p !~ /(^|[^A-Za-z0-9_])this$/ && p !~ /(^|[^A-Za-z0-9_])\([ \t\n]*this[ \t\n]*\)$/)
				continue
			sub(/(\([ \t\n]*this[ \t\n]*\)|this)$/, "", p)
			sub(/[ \t\n]*$/, "", p)
		} else if (p ~ /\.$/)
			continue
		if (p ~ /[*&]$/)
			continue
		print substr(B, k, len)
	}
}
