// Text from a screenshot: recognises the text in the image on the clipboard (Windows OCR, offline).
#pragma once
#include "common.h"

namespace ocr {
// Reads the bitmap currently on the clipboard. Call on the UI thread (clipboard access).
bool GrabClipboardImage(std::vector<uint32_t>& bgra, int& w, int& h);
// Recognises text in a BGRA image. Blocking; call on a worker (MTA) thread.
bool Recognize(const std::vector<uint32_t>& bgra, int w, int h, std::wstring& text, std::wstring& lang);
bool HasImageOnClipboard();
}
