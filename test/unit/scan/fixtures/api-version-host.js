// check-api-version.sh lets this file through: /api/v1 is the box's own
// interface, and the other addresses belong to other services, each path
// after a host name, a host name with its closing dot, a port or a
// bracketed address.
var paths = ['/api/v1/x', 'https://example.org/api/v2/x'];
var dot = 'https://example.org./api/v2/x';
var port = 'https://example.org:8080/api/v2/x';
var ipv6 = 'https://[2001:db8::1]/api/v2/x';
