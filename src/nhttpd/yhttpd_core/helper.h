//=============================================================================
// YHTTPD
// Helper
//=============================================================================

#ifndef __yhttpd_helper_h__
#define __yhttpd_helper_h__
// c++
#include <string>
#include <vector>
#include "ytypes_globals.h"

//-----------------------------------------------------------------------------
int minmax(int value,int min, int max);
void correctTime(struct tm *zt);

//-----------------------------------------------------------------------------
// String Converter
//-----------------------------------------------------------------------------
std::string itoa(unsigned int conv);
std::string itoh(unsigned int conv);
std::string decodeString(std::string encodedString);
std::string encodeString(const std::string &decodedString);
std::string string_tolower(std::string str);

//-----------------------------------------------------------------------------
// String Helpers
//-----------------------------------------------------------------------------
std::string trim(std::string const& source, char const* delims = " \t\r\n");
void replace(std::string &str, const std::string &find_what, const std::string &replace_with);
std::string string_printf(const char *fmt, ...);
bool ySplitString(std::string str, std::string delimiter, std::string& left, std::string& right);
bool ySplitStringExact(std::string str, std::string delimiter, std::string& left, std::string& right);
bool ySplitStringLast(std::string str, std::string delimiter, std::string& left, std::string& right);
CStringArray ySplitStringVector(std::string str, std::string delimiter);
// The ext:type pairs of a mod_sendfile.mime_types value, with every pair of
// defaults whose extension it does not name added at its end. A js kept as
// text/plain, as the configuration shipped before version 6 said, takes the
// type defaults gives js: a browser runs no module script that is not sent
// as JavaScript. Every other pair is kept as it was set.
std::string mergeMimeTypes(const std::string &configured, const std::string &defaults);
bool nocase_compare (char c1, char c2);
std::string timeString(time_t time);
bool write_to_file(std::string filename, std::string content, bool append=false);
// Reads fd to its end into out. False on a read error and as soon as more
// than limit bytes have come; a file of exactly limit bytes is read. The
// limit holds while reading, whatever size the file had when it was opened.
// out is empty when the call fails.
bool readWhole(int fd, size_t limit, std::string &out);
// text without the lines that hold a value not to be shown: a line with a
// '=' is left out when the name before the first one is a secret by
// ylog::secretParam. Every other line stays as it is, a line without '='
// and a last line without its line end among them. A line ends at '\n'; a
// '\r' before it is part of the line.
std::string withoutSecretLines(const std::string &text);

//-----------------------------------------------------------------------------
// JSON Helpers
//-----------------------------------------------------------------------------
std::string json_out_quote_convert(std::string _str);
std::string json_out_pair(std::string _key, std::string _value);
std::string json_out_success(std::string _result);
std::string json_out_error(std::string _error);
std::string json_convert_string(std::string s);
/// Returns true if ch is a control character (in range [0,32]).
static inline bool isControlCharacter(char ch) { return ch > 0 && ch <= 0x1F;}

//-----------------------------------------------------------------------------
// Script Helpers
//-----------------------------------------------------------------------------
std::string yExecuteScript(std::string cmd);

// Value of a request header by name, compared without regard to case: the
// parser keeps names as the client wrote them, and clients write them as
// they please. Empty when the header is absent.
std::string header_value(const CStringList &headers, const char *name);

#endif /* __yhttpd_helper_h__ */
