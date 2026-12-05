#include "keys.h"
#include <cctype>
#include <map>

namespace {

void tap(std::vector<KeyEvent>& events, int key, const std::vector<int>& modifiers)
{
	for (int modifier : modifiers) events.push_back({modifier, true});
	events.push_back({key, true});
	events.push_back({key, false});
	for (auto it = modifiers.rbegin(); it != modifiers.rend(); ++it) events.push_back({*it, false});
}

bool typedWithShift(char c)
{
	static const std::string shifted = "~!@#$%^&*()_+{}|:\"<>?";
	return std::isupper((unsigned char)c) || shifted.find(c) != std::string::npos;
}

}

std::vector<KeyEvent> parseKeys(const std::string& notation, std::string& error)
{
	static const std::map<std::string, int> named = {
		{"esc", Key::escape}, {"cr", Key::enter}, {"return", Key::enter}, {"enter", Key::enter}, {"bs", Key::backspace},
		{"tab", Key::tab}, {"del", Key::del}, {"space", Key::space}, {"lt", '<'}, {"left", Key::left}, {"right", Key::right},
		{"up", Key::up}, {"down", Key::down}, {"pageup", Key::pageUp}, {"pagedown", Key::pageDown}, {"home", Key::home}, {"end", Key::end},
	};
	std::vector<KeyEvent> events;
	error.clear();
	size_t i = 0;
	while (i < notation.size()) {
		char c = notation[i];
		size_t close = (c == '<' ? notation.find('>', i) : std::string::npos);
		if (close == std::string::npos) {
			tap(events, (unsigned char)c, typedWithShift(c) ? std::vector<int>{Key::shift} : std::vector<int>{});
			i++;
			continue;
		}
		std::string inside = notation.substr(i + 1, close - i - 1);
		// the mouse, e.g. <Click:100,200> or <Wheel:100,200,3>
		size_t colon = inside.find(':');
		if (colon != std::string::npos) {
			std::string name;
			for (char ch : inside.substr(0, colon)) name += (char)std::tolower((unsigned char)ch);
			std::vector<int> numbers;
			std::string number;
			for (char ch : inside.substr(colon + 1) + ",") {
				if (ch == ',') {
					if (number.empty() || number == "-") break;
					numbers.push_back(std::stoi(number));
					number.clear();
				}
				else if (std::isdigit((unsigned char)ch) || (ch == '-' && number.empty())) number += ch;
				else break;
			}
			KeyEvent event;
			bool known = true;
			if (name == "mousedown" || name == "click") event.kind = KeyEvent::Kind::mouseDown;
			else if (name == "mousedrag") event.kind = KeyEvent::Kind::mouseDrag;
			else if (name == "mouseup") event.kind = KeyEvent::Kind::mouseUp;
			else if (name == "wheel") event.kind = KeyEvent::Kind::wheel;
			else known = false;
			size_t wanted = (event.kind == KeyEvent::Kind::wheel ? 3 : 2);
			if (!known || numbers.size() != wanted) {
				error = "unknown mouse event <" + inside + ">";
				return {};
			}
			event.x = numbers[0];
			event.y = numbers[1];
			if (wanted == 3) event.lines = numbers[2];
			events.push_back(event);
			if (name == "click") {
				event.kind = KeyEvent::Kind::mouseUp;
				events.push_back(event);
			}
			i = close + 1;
			continue;
		}
		std::vector<int> modifiers;
		// the modifiers, e.g. C-S- in <C-S-Left>
		while (inside.size() > 2 && inside[1] == '-') {
			char m = (char)std::toupper((unsigned char)inside[0]);
			if (m == 'S') modifiers.push_back(Key::shift);
			else if (m == 'C') modifiers.push_back(Key::control);
			else if (m == 'A' || m == 'M') modifiers.push_back(Key::alt);
			else break;
			inside = inside.substr(2);
		}
		std::string lower;
		for (char ch : inside) lower += (char)std::tolower((unsigned char)ch);
		// a modifier pressed or released alone, held across the keys between, e.g. <CtrlDown>==<CtrlUp>
		static const std::map<std::string, KeyEvent> holds = {
			{"shiftdown", {Key::shift, true}}, {"shiftup", {Key::shift, false}}, {"ctrldown", {Key::control, true}},
			{"ctrlup", {Key::control, false}}, {"altdown", {Key::alt, true}}, {"altup", {Key::alt, false}},
		};
		auto hold = holds.find(lower);
		auto it = named.find(lower);
		if (hold != holds.end() && modifiers.empty()) {
			events.push_back(hold->second);
		}
		else if (it != named.end()) {
			tap(events, it->second, modifiers);
		}
		else if (inside.size() == 1) {
			// a character with modifiers, e.g. <C-v>
			tap(events, (unsigned char)inside[0], modifiers);
		}
		else {
			error = "unknown key <" + notation.substr(i + 1, close - i - 1) + ">";
			return {};
		}
		i = close + 1;
	}
	return events;
}
