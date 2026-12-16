#pragma once
#include <windows.h>
#include <memory>
#include <string>
#include "image_utils.h"

// Native Windows.Media.Ocr text extraction. Recognition runs in a short-lived child process (see Run); the
// result is posted to the host window as WM_APP_OCR (lParam = OcrResult*, take it with Ocr_Take).
enum class OcrTarget { Quick, Editor };

struct OcrResult {
    OcrTarget target = OcrTarget::Quick;
    bool engineOk = false;   // false: no OCR recognizer language installed
    std::wstring text;       // lines separated by "\r\n", paragraphs by a blank line
};

bool Ocr_Start(Image img, OcrTarget target);    // false when busy or the image is empty
std::unique_ptr<OcrResult> Ocr_Take(LPARAM lParam);  // joins the worker, frees its resources
bool Ocr_IsBusy();
void Ocr_Join();                                 // at shutdown
// Entry point of the "Owlshot.exe --ocr-worker <section> <pipe>" child process.
int Ocr_WorkerMain(const wchar_t* mapArg, const wchar_t* pipeArg);
int Ocr_CountChars(const std::wstring& text);    // user-perceived characters (CRLF = 1, surrogate pair = 1)
