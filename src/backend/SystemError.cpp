#include "SystemError.h"

#include "Unicode.h"

#include <QObject>

#include "Common/MyWindows.h"
#include "Windows/ErrorMsg.h"

QString systemErrorText(long result)
{
  const HRESULT hr = HRESULT(result);
  if (hr == E_OUTOFMEMORY)
    return QObject::tr("not enough memory");
  const QString code = QStringLiteral("0x%1").arg(quint32(hr), 8, 16, QLatin1Char('0'));
  QString text = u2q(NWindows::NError::MyFormatMessage(DWORD(hr))).trimmed();
  // The engine formats POSIX codes as "errno=13 : Permission denied".
  if (text.startsWith(QLatin1String("errno=")))
  {
    const int separator = int(text.indexOf(QLatin1String(" : ")));
    if (separator > 0)
      text = text.mid(separator + 3);
  }
  return text.isEmpty() ? code : text;
}
