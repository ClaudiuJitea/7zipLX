#pragma once

#include <QString>

// Readable text for a 7-Zip HRESULT or a system error code ("Permission
// denied"), falling back to the hexadecimal code.
QString systemErrorText(long result);
