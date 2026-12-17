// HelixGram Desktop — version metadata & lightweight EN/RU helper.
#pragma once

#include "lang/lang_instance.h"

#include <QtCore/QString>

namespace Helix {

inline constexpr auto kVersionStr = "7.5.3.2";
inline constexpr auto kBuildNumber = 2;
inline constexpr auto kRepoOwner = "Dushnilin";
inline constexpr auto kRepoName = "HelixGram-Desktop";

[[nodiscard]] inline bool IsRussianUi() {
	const auto id = Lang::GetInstance().id();
	return id.startsWith(u"ru"_q, Qt::CaseInsensitive)
		|| id.startsWith(u"be"_q, Qt::CaseInsensitive)
		|| id.startsWith(u"kk"_q, Qt::CaseInsensitive);
}

[[nodiscard]] inline QString Tr(const QString &en, const QString &ru) {
	return IsRussianUi() ? ru : en;
}

} // namespace Helix
