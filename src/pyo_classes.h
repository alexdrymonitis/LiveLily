#ifndef PYO_CLASSES_H
#define PYO_CLASSES_H

#include <map>
#include <string>

// the Python code of the synths made with the signal generators of Pyo, by name (e.g. "sineloop")
// defined in pyo_classes.cpp
extern std::map<std::string, std::string> pyoClasses;
// the Python code of the stacks of Pyo objects of instruments (see \instname.stack), defined in pyo_classes.cpp
extern const char* pyoStackHelpers;

#endif
