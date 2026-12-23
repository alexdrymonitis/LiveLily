#pragma once

#include <cstddef>
#include <string_view>

// double quotes: a string is in double quotes, and inside a string a pair of quotes after ^ or _ (the text of a note in a melodic
// line, e.g. c'4^"dolce") is nested in it, so a string can hold a melodic line with text (e.g. "\inst1 c'4^"dolce e" d'"); the
// quote after ^ or _ opens a pair when text follows it, as the text of a note does, so a string that ends with ^ or _ still ends
// at its quote (e.g. "x_" 5); quoteDepth is 0 outside quotes, 1 inside a string and 2 inside a nested pair; called at a double
// quote (str[i] == '"'), it gives whether what follows it is inside quotes
inline bool stepQuotes(std::string_view str, size_t i, int& quoteDepth)
{
	if (quoteDepth == 0) quoteDepth = 1;
	else if (quoteDepth == 2) quoteDepth = 1;
	else if (i > 0 && (str[i-1] == '^' || str[i-1] == '_') && i + 1 < str.size() && str[i+1] != ' ' && str[i+1] != '\t' &&
			str[i+1] != '"' && str[i+1] != '}') quoteDepth = 2;
	else quoteDepth = 0;
	return quoteDepth > 0;
}
