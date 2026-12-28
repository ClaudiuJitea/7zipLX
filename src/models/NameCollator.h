#pragma once

#include <QCollator>
#include <QLocale>

// Orders names the way people read them: "file2" before "file10", whatever
// the case.  Qt ignores both settings in the C locale, which some systems and
// remote sessions use, so English rules stand in for it.
inline QCollator nameCollator()
{
  QCollator collator;
  if (collator.locale().language() == QLocale::C)
    collator.setLocale(QLocale(QLocale::English, QLocale::UnitedStates));
  collator.setNumericMode(true);
  collator.setCaseSensitivity(Qt::CaseInsensitive);
  return collator;
}
