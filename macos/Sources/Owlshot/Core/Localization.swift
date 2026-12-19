import Foundation

enum Lang: String, Codable, CaseIterable {
    case en, tr

    /// Turkish when the system prefers it, English otherwise.
    static var system: Lang {
        (Locale.preferredLanguages.first ?? "en").hasPrefix("tr") ? .tr : .en
    }

    /// Used for case mapping (Turkish i/İ, ı/I).
    var locale: Locale { Locale(identifier: self == .tr ? "tr_TR" : "en_US") }
}

/// Current UI language. Every visible string goes through `L(_:)`.
enum Strings {
    static var lang: Lang = .en

    static func text(_ id: S, _ lang: Lang) -> String {
        let pair = id.pair
        return lang == .tr ? pair.tr : pair.en
    }
}

/// Localized string in the current UI language.
func L(_ id: S) -> String { Strings.text(id, Strings.lang) }

/// String table: the Windows `localization.h` table (EN/TR, same order) adapted to macOS, plus macOS-only entries.
/// `pair` switches over every case, so the compiler guarantees both languages exist for each id.
enum S: CaseIterable {
    // Windows table
    case appName, titleVersion, navCapture, navShortcuts, navVideo, navSettings, statusIdle, statusCapturing
    case captureImage, captureImageSub, recordVideo, recordVideoSub, shortcuts, shortcutsHint
    case screenshot, screenVideo, pinToScreen, colorPicker, includeMic, systemAudio
    case copyToClipboard, copyToClipboardSub, outputFolder, chooseFolder, language, languageSub
    case launchAtLogin, launchAtLoginSub, resetDefaults, pressKeys, videoFormat, videoFormatValue, audioSources
    case about, configFile, trayCapture, trayRecord, trayLanguage, traySettings, trayExit
    case langEnglish, langTurkish, tipMinimize, tipClose, tipHideToTray, tipChangeShortcut
    case toastSavedTitle, toastCopiedTitle, toastCopiedText, toastColorCopiedTitle, toastSaveFailed, toastClipboardFailed
    case toastRunningTitle, toastRunningText, toastHotkeyFailTitle, toastHotkeyFailText, toastDuplicateKey
    case toastRecordingTitle, toastRecordingText
    case ovCopy, ovSave, ovPin, ovCancel, ovHint, ovColorHint, keyNone
    case toolArrow, toolRect, toolPen, toolHighlighter, toolPixelate, toolText, toolColor, toolUndo
    case pinOpacity, pinClose, toastHexCopied, ovRecord, ovVideoHint, statusRecording, trayStopRecord, toastRecSavedTitle
    case pvTitle, pvCopy, pvOpenFolder, pvDelete, pvClose, pvCopiedText, pvPlayError, pvDeleteFailed
    case ocrQuick, ocrEditor, ocrHint, ocrJoin, ocrClean, ocrUpper, ocrLower, ocrCopy, ocrCopiedFmt
    case ocrNoText, ocrNoEngine, ocrBusy, ocrEditorHint, ocrTip
    case statusWindowOpen, quickSettings, ocrQuickSub, ocrEditorSub, pinSub, colorPickerSub, tipMaximize, tipRestore
    case toolEmoji, toolCustomColor, toolMoreEmoji, toolStep, toolSpotlight, toolMagnifier, toolTextPill
    case pickerGif, emojiSearch, emojiRecent, emojiNoResults, gifImport, gifHint, gifImportFailed
    case toolRedo, toolSelect
    case updCheck, updChecking, updAuto, updAutoSub, updSection, updCurrentFmt, updAvailableFmt, updNow, updLater
    case updReleaseNotes, updUpToDate, updUpToDateFmt, updCheckFailed, updNoAsset, updNoWrite, updDownloading, updFailed
    case updTryAgain, updClickToUpdate, updBadChecksum
    // macOS additions
    case toolColorTitle, toolWidthTitle, eyedropperHint, chooseButton, frameRate, fpsFormat
    case recPause, recResume, recStop, recPaused, pvSaveAs, pvSavedText, ocrSaveTxt, ocrSavedText
    case permScreenTitle, permScreenText, permMicText, launchAtLoginFailed, trayOpen, settingsTitle, pinCopy, pinSave
    case pinOriginalSize, hotkeyReserved

    // swiftlint:disable:next function_body_length cyclomatic_complexity
    var pair: (en: String, tr: String) {
        switch self {
        case .appName: return ("Owlshot", "Owlshot")
        case .titleVersion: return ("Owlshot v\(AppEnv.version)", "Owlshot v\(AppEnv.version)")
        case .navCapture: return ("Capture", "Yakala")
        case .navShortcuts: return ("Shortcuts", "Kısayollar")
        case .navVideo: return ("Video & Audio", "Video ve Ses")
        case .navSettings: return ("Settings", "Ayarlar")
        case .statusIdle: return ("Idle", "Boşta")
        case .statusCapturing: return ("Capturing", "Yakalanıyor")
        case .captureImage: return ("Capture Image", "Görüntü Yakala")
        case .captureImageSub: return ("Take a screenshot of your screen", "Ekranınızın görüntüsünü alın")
        case .recordVideo: return ("Record Video", "Video Kaydet")
        case .recordVideoSub: return ("Start recording your screen", "Ekranınızı kaydetmeye başlayın")
        case .shortcuts: return ("Shortcuts", "Kısayollar")
        case .shortcutsHint: return ("Click a shortcut to change it. Press Esc to cancel.",
                                     "Değiştirmek için bir kısayola tıklayın. İptal için Esc tuşuna basın.")
        case .screenshot: return ("Screenshot", "Ekran Görüntüsü")
        case .screenVideo: return ("Screen Video", "Ekran Videosu")
        case .pinToScreen: return ("Pin to Screen", "Ekrana Sabitle")
        case .colorPicker: return ("Color Picker", "Renk Seçici")
        case .includeMic: return ("Include Microphone", "Mikrofonu Dahil Et")
        case .systemAudio: return ("System Audio", "Sistem Sesi")
        case .copyToClipboard: return ("Copy to Clipboard", "Panoya Kopyala")
        case .copyToClipboardSub: return ("Also copy saved screenshots to the clipboard", "Kaydedilen görüntüleri panoya da kopyala")
        case .outputFolder: return ("Output Folder", "Çıktı Klasörü")
        case .chooseFolder: return ("Choose output folder", "Çıktı klasörünü seçin")
        case .language: return ("Language", "Dil")
        case .languageSub: return ("Switches instantly, no restart needed", "Anında değişir, yeniden başlatma gerekmez")
        case .launchAtLogin: return ("Launch at Login", "Oturum Açılışında Başlat")
        case .launchAtLoginSub: return ("Start silently in the menu bar", "Menü çubuğunda sessizce başlat")
        case .resetDefaults: return ("Reset to defaults", "Varsayılanlara sıfırla")
        case .pressKeys: return ("Press keys…", "Tuşlara basın…")
        case .videoFormat: return ("Video Format", "Video Biçimi")
        case .videoFormatValue: return ("MP4  •  H.264  •  AAC", "MP4  •  H.264  •  AAC")
        case .audioSources: return ("Audio Sources", "Ses Kaynakları")
        case .about: return ("About", "Hakkında")
        case .configFile: return ("Config file", "Yapılandırma dosyası")
        case .trayCapture: return ("Capture Screen", "Ekranı Yakala")
        case .trayRecord: return ("Record Screen", "Ekranı Kaydet")
        case .trayLanguage: return ("Language", "Dil")
        case .traySettings: return ("Settings…", "Ayarlar…")
        case .trayExit: return ("Quit Owlshot", "Owlshot'tan Çık")
        case .langEnglish: return ("English", "English")
        case .langTurkish: return ("Türkçe", "Türkçe")
        case .tipMinimize: return ("Minimize", "Simge durumuna küçült")
        case .tipClose: return ("Close to menu bar", "Menü çubuğuna kapat")
        case .tipHideToTray: return ("Running in the menu bar", "Menü çubuğunda çalışıyor")
        case .tipChangeShortcut: return ("Click to change", "Değiştirmek için tıklayın")
        case .toastSavedTitle: return ("Screenshot saved", "Ekran görüntüsü kaydedildi")
        case .toastCopiedTitle: return ("Copied to clipboard", "Panoya kopyalandı")
        case .toastCopiedText: return ("The selection is ready to paste.", "Seçim yapıştırılmaya hazır.")
        case .toastColorCopiedTitle: return ("Color copied", "Renk kopyalandı")
        case .toastSaveFailed: return ("The file could not be saved.", "Dosya kaydedilemedi.")
        case .toastClipboardFailed: return ("The clipboard is busy. Try again.", "Pano meşgul. Tekrar deneyin.")
        case .toastRunningTitle: return ("Owlshot is still running", "Owlshot çalışmaya devam ediyor")
        case .toastRunningText: return ("It lives in the menu bar. Click the owl for options.",
                                        "Menü çubuğunda çalışıyor. Seçenekler için baykuşa tıklayın.")
        case .toastHotkeyFailTitle: return ("Shortcut unavailable", "Kısayol kullanılamıyor")
        case .toastHotkeyFailText: return ("In use by macOS or another app: ", "macOS veya başka bir uygulama kullanıyor: ")
        case .toastDuplicateKey: return ("This shortcut is already assigned.", "Bu kısayol zaten atanmış.")
        case .toastRecordingTitle: return ("Screen recording", "Ekran kaydı")
        case .toastRecordingText: return ("The recording could not be started or saved.", "Kayıt başlatılamadı veya kaydedilemedi.")
        case .ovCopy: return ("Copy", "Kopyala")
        case .ovSave: return ("Save PNG", "PNG Kaydet")
        case .ovPin: return ("Pin", "Sabitle")
        case .ovCancel: return ("Cancel", "İptal")
        case .ovHint: return ("Drag to select  •  Click for full screen  •  C copy color  •  Return copy  •  Esc cancel",
                              "Seçmek için sürükleyin  •  Tüm ekran için tıklayın  •  C renk kopyala  •  Return kopyala  •  Esc iptal")
        case .ovColorHint: return ("Click or press C to copy the color  •  Esc cancel", "Rengi kopyalamak için tıklayın veya C  •  Esc iptal")
        case .keyNone: return ("None", "Yok")
        case .toolArrow: return ("Arrow", "Ok")
        case .toolRect: return ("Rectangle", "Dikdörtgen")
        case .toolPen: return ("Pen", "Kalem")
        case .toolHighlighter: return ("Highlighter", "Vurgulayıcı")
        case .toolPixelate: return ("Pixelate", "Pikselleştir")
        case .toolText: return ("Text", "Metin")
        case .toolColor: return ("Color & width", "Renk ve kalınlık")
        case .toolUndo: return ("Undo  ⌘Z", "Geri al  ⌘Z")
        case .pinOpacity: return ("Opacity", "Opaklık")
        case .pinClose: return ("Close", "Kapat")
        case .toastHexCopied: return ("Copied", "Kopyalandı")
        case .ovRecord: return ("Record", "Kaydı başlat")
        case .ovVideoHint: return ("Drag to select an area  •  Click for full screen  •  Return record  •  Esc cancel",
                                   "Alan seçmek için sürükleyin  •  Tüm ekran için tıklayın  •  Return kayıt  •  Esc iptal")
        case .statusRecording: return ("Recording", "Kaydediliyor")
        case .trayStopRecord: return ("Stop Recording", "Kaydı Durdur")
        case .toastRecSavedTitle: return ("Recording saved", "Kayıt kaydedildi")
        case .pvTitle: return ("Recording preview", "Kayıt önizleme")
        case .pvCopy: return ("Copy Video", "Videoyu Kopyala")
        case .pvOpenFolder: return ("Show in Finder", "Finder'da Göster")
        case .pvDelete: return ("Delete", "Sil")
        case .pvClose: return ("Close", "Kapat")
        case .pvCopiedText: return ("The video file is ready to paste (⌘V).", "Video dosyası yapıştırılmaya hazır (⌘V).")
        case .pvPlayError: return ("The video could not be played.", "Video oynatılamadı.")
        case .pvDeleteFailed: return ("The file could not be moved to the Trash.", "Dosya Çöp Sepeti'ne taşınamadı.")
        case .ocrQuick: return ("Quick OCR", "Hızlı OCR")
        case .ocrEditor: return ("OCR Editor", "Düzenlemeli OCR")
        case .ocrHint: return ("Drag over the text to extract  •  Click for full screen  •  Esc cancel",
                               "Metni seçmek için sürükleyin  •  Tüm ekran için tıklayın  •  Esc iptal")
        case .ocrJoin: return ("Join Lines", "Satırları Birleştir")
        case .ocrClean: return ("Clean Spaces", "Boşlukları Temizle")
        case .ocrUpper: return ("UPPERCASE", "BÜYÜK HARF")
        case .ocrLower: return ("lowercase", "küçük harf")
        case .ocrCopy: return ("Copy Text", "Metni Kopyala")
        case .ocrCopiedFmt: return ("Copied %d characters", "%d karakter kopyalandı")
        case .ocrNoText: return ("No text was found in the selection.", "Seçimde metin bulunamadı.")
        case .ocrNoEngine: return ("Text recognition is not available on this Mac.", "Bu Mac'te metin tanıma kullanılamıyor.")
        case .ocrBusy: return ("Text recognition is still running.", "Metin tanıma hâlâ sürüyor.")
        case .ocrEditorHint: return ("⌘Return copy  •  Esc close", "⌘Return kopyala  •  Esc kapat")
        case .ocrTip: return ("Extract text (OCR)", "Metni çıkar (OCR)")
        case .statusWindowOpen: return ("Window Open", "Pencere Açık")
        case .quickSettings: return ("Quick Settings", "Hızlı Ayarlar")
        case .ocrQuickSub: return ("Copy text from any area instantly", "Herhangi bir alandan metni anında kopyala")
        case .ocrEditorSub: return ("Extract, clean up and edit text", "Metni çıkar, temizle ve düzenle")
        case .pinSub: return ("Keep a snapshot always on top", "Bir görüntüyü her zaman üstte tut")
        case .colorPickerSub: return ("Copy the HEX color of any pixel", "Herhangi bir pikselin HEX rengini kopyala")
        case .tipMaximize: return ("Maximize", "Ekranı kapla")
        case .tipRestore: return ("Restore down", "Önceki boyutuna getir")
        case .toolEmoji: return ("Emoji & GIF", "Emoji ve GIF")
        case .toolCustomColor: return ("Custom color…", "Özel renk…")
        case .toolMoreEmoji: return ("More emoji", "Daha fazla emoji")
        case .toolStep: return ("Step number (1, 2, 3…)", "Adım numarası (1, 2, 3…)")
        case .toolSpotlight: return ("Spotlight: dim everything else", "Odak: geri kalanı karart")
        case .toolMagnifier: return ("Magnifier 2×  •  Shift 3×", "Büyüteç 2×  •  Shift 3×")
        case .toolTextPill: return ("Text background", "Metin arka planı")
        case .pickerGif: return ("GIF", "GIF")
        case .emojiSearch: return ("Search emoji", "Emoji ara")
        case .emojiRecent: return ("Recent", "Son kullanılanlar")
        case .emojiNoResults: return ("No emoji found", "Emoji bulunamadı")
        case .gifImport: return ("Import GIF…", "GIF içe aktar…")
        case .gifHint: return ("Paste or drop .gif files", ".gif dosyalarını yapıştır veya bırak")
        case .gifImportFailed: return ("Could not open the GIF", "GIF açılamadı")
        case .toolRedo: return ("Redo  ⇧⌘Z", "Yinele  ⇧⌘Z")
        case .toolSelect: return ("Select / Move  •  Del to delete", "Seç / Taşı  •  Del ile sil")
        case .updCheck: return ("Check for Updates", "Güncellemeleri Denetle")
        case .updChecking: return ("Checking…", "Denetleniyor…")
        case .updAuto: return ("Check for updates on startup", "Açılışta güncellemeleri denetle")
        case .updAutoSub: return ("Silently, once per launch (GitHub Releases)", "Sessizce, her açılışta bir kez (GitHub Releases)")
        case .updSection: return ("Software Update", "Yazılım Güncellemesi")
        case .updCurrentFmt: return ("Current version: %@", "Kullanılan sürüm: %@")
        case .updAvailableFmt: return ("Owlshot %@ is available", "Owlshot %@ yayınlandı")
        case .updNow: return ("Update Now", "Şimdi Güncelle")
        case .updLater: return ("Later", "Daha Sonra")
        case .updReleaseNotes: return ("Release notes", "Sürüm notları")
        case .updUpToDate: return ("Owlshot is up to date", "Owlshot güncel")
        case .updUpToDateFmt: return ("You have the latest version (%@).", "En son sürümü kullanıyorsunuz (%@).")
        case .updCheckFailed: return ("Could not check for updates. Check your internet connection and try again.",
                                      "Güncellemeler denetlenemedi. İnternet bağlantınızı kontrol edip tekrar deneyin.")
        case .updNoAsset: return ("This release has no download for this platform yet.", "Bu sürümde henüz bu platform için indirme yok.")
        case .updNoWrite: return ("Owlshot cannot replace itself here. Move Owlshot.app to the Applications folder and try again.",
                                  "Owlshot kendini burada değiştiremiyor. Owlshot.app'i Uygulamalar klasörüne taşıyıp tekrar deneyin.")
        case .updDownloading: return ("Downloading the update…", "Güncelleme indiriliyor…")
        case .updFailed: return ("The update could not be installed", "Güncelleme yüklenemedi")
        case .updTryAgain: return ("Check your internet connection and try again.", "İnternet bağlantınızı kontrol edip tekrar deneyin.")
        case .updClickToUpdate: return ("Choose Check for Updates in the menu bar to install it.",
                                        "Yüklemek için menü çubuğunda Güncellemeleri Denetle'yi seçin.")
        case .updBadChecksum: return ("The download did not match the release's SHA-256 checksum. Nothing was changed.",
                                      "İndirilen dosya sürümün SHA-256 sağlama toplamıyla eşleşmedi. Hiçbir şey değiştirilmedi.")
        case .toolColorTitle: return ("Color", "Renk")
        case .toolWidthTitle: return ("Width", "Kalınlık")
        case .eyedropperHint: return ("Press C to copy the color under the cursor", "İmlecin altındaki rengi kopyalamak için C")
        case .chooseButton: return ("Choose…", "Seç…")
        case .frameRate: return ("Frame Rate", "Kare Hızı")
        case .fpsFormat: return ("%d FPS", "%d FPS")
        case .recPause: return ("Pause", "Duraklat")
        case .recResume: return ("Resume", "Devam et")
        case .recStop: return ("Stop & save", "Durdur ve kaydet")
        case .recPaused: return ("Paused", "Duraklatıldı")
        case .pvSaveAs: return ("Save As…", "Farklı Kaydet…")
        case .pvSavedText: return ("Saved to ", "Kaydedildi: ")
        case .ocrSaveTxt: return ("Save .txt", ".txt Kaydet")
        case .ocrSavedText: return ("Text saved", "Metin kaydedildi")
        case .permScreenTitle: return ("Screen Recording permission needed", "Ekran Kaydı izni gerekli")
        case .permScreenText: return ("Allow Owlshot in System Settings › Privacy & Security › Screen Recording, then try again.",
                                      "Sistem Ayarları › Gizlilik ve Güvenlik › Ekran Kaydı bölümünde Owlshot'a izin verip tekrar deneyin.")
        case .permMicText: return ("Microphone access is off, recording without it.", "Mikrofon izni kapalı, mikrofonsuz kaydediliyor.")
        case .launchAtLoginFailed: return ("Launch at Login could not be changed.", "Oturum açılışında başlatma ayarı değiştirilemedi.")
        case .trayOpen: return ("Open Owlshot", "Owlshot'u Aç")
        case .settingsTitle: return ("Settings", "Ayarlar")
        case .pinCopy: return ("Copy", "Kopyala")
        case .pinSave: return ("Save PNG", "PNG Kaydet")
        case .pinOriginalSize: return ("Original Size", "Orijinal Boyut")
        case .hotkeyReserved: return ("Reserved by macOS", "macOS tarafından ayrılmış")
        }
    }
}
