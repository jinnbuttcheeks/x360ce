// x360ce Lite. Part of x360ce, free software under the GNU Lesser General Public License,
// version 3 or later. It comes without any warranty. See Native/lgpl-3.0.txt.

// What to change in HidHide's settings to hide a controller, and to take exactly that back. No Windows calls here.
#pragma once
#include <string>
#include <string_view>
#include <vector>

namespace lite {

using Texts = std::vector<std::wstring>;

// Paths are the same in capital and small letters.
constexpr wchar_t upper(wchar_t c) noexcept { return c >= L'a' && c <= L'z' ? static_cast<wchar_t>(c - L'a' + L'A') : c; }

constexpr bool same_text(std::wstring_view a, std::wstring_view b) noexcept {
	if (a.size() != b.size())
		return false;
	for (size_t i = 0; i < a.size(); i++)
		if (upper(a[i]) != upper(b[i]))
			return false;
	return true;
}

inline bool contains(const Texts& list, std::wstring_view text) noexcept {
	for (const auto& entry : list)
		if (same_text(entry, text))
			return true;
	return false;
}

// HidHide's lists are texts one after another, each ended by a zero, and one more zero at the end.
inline Texts split_multi(std::wstring_view data) {
	Texts list;
	while (!data.empty() && data[0] != 0) {
		const size_t end = data.find(L'\0');
		list.emplace_back(data.substr(0, end));
		if (end == data.npos)
			break;
		data.remove_prefix(end + 1);
	}
	return list;
}

inline std::wstring join_multi(const Texts& list) {
	std::wstring data;
	for (const auto& entry : list)
		data.append(entry).push_back(L'\0');
	if (list.empty())
		data.push_back(L'\0');
	data.push_back(L'\0');
	return data;
}

// The entries of the first list that are not in the second, in their order.
inline Texts without(const Texts& list, const Texts& removed) {
	Texts kept;
	for (const auto& entry : list)
		if (!contains(removed, entry))
			kept.push_back(entry);
	return kept;
}

struct HideSettings {
	Texts devices;        // Hidden from every program ...
	Texts programs;       // ... but these, or from only these when inverse.
	bool active = false;
	bool inverse = false;
	bool operator==(const HideSettings&) const = default;
};

// What this program added, and may take back.
struct HideRecord {
	Texts devices;
	std::wstring program;
	bool active = false;

	bool empty() const noexcept { return devices.empty() && program.empty() && !active; }
};

enum class HidePlan : unsigned char { Ready, Inverse, OthersListed };

// Changes both to what hiding these devices needs. Leaves them alone when it cannot be done without changing what
// the owner of the PC set up.
inline HidePlan plan_hide(HideSettings& settings, HideRecord& record, const Texts& devices, const std::wstring& program) {
	if (settings.inverse)
		return HidePlan::Inverse;
	if (!settings.active && !without(without(settings.devices, devices), record.devices).empty())
		return HidePlan::OthersListed;
	if (!contains(settings.programs, program)) {
		settings.programs.push_back(program);
		record.program = program;
	}
	for (const auto& device : devices)
		if (!contains(settings.devices, device)) {
			settings.devices.push_back(device);
			record.devices.push_back(device);
		}
	if (!settings.active)
		settings.active = record.active = true;
	return HidePlan::Ready;
}

// Takes back what the record names. HidHide stays on when somebody listed another device in the meantime.
inline void plan_show(HideSettings& settings, const HideRecord& record) {
	settings.devices = without(settings.devices, record.devices);
	if (!record.program.empty())
		settings.programs = without(settings.programs, { record.program });
	if (record.active && settings.devices.empty())
		settings.active = false;
}

}
