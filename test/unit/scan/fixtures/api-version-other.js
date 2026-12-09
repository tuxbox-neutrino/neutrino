// check-api-version.sh reports every line below that starts with var: each
// names a version the box does not answer, beside its own interface,
// relative to the page or without the leading slash. check-local counts
// the lines it reports, so a scan that misses one of these ways fails.
var paths = ['/api/v1/x', '/api/v2/x'];
var here = './api/v4/x';
var up = '../../api/v4/x';
var bare = 'api/v4/x';
