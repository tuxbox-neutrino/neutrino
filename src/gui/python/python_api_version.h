/*
 * this is only used in two code files, so put it into its own
 * header to reduce complete neutrino rebuilding all the time due
 * to pyinstance.h changes
 */
#define PYTHON_API_VERSION_MAJOR 1
#define PYTHON_API_VERSION_MINOR 28

#include <string>

/* The Python that neutrino runs its scripts with: "Python 3.13.1". */
std::string PythonInterpreterVersion(void);
