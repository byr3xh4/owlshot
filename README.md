# Owlshot

[English](#english) · [Türkçe](#türkçe)

---

## English

**Owlshot** — Lightweight native cross-platform screen capture, annotation & OCR tool for Windows (C++) and macOS (Swift).

### Download

Get the latest version from **[Releases → Latest](https://github.com/byr3xh4/owlshot/releases/latest)**:

| Platform | File | Requirements |
|---|---|---|
| Windows | `Owlshot.exe` (single portable exe) | Windows 10 2004+ / Windows 11, x64 |
| macOS | `Owlshot-macOS.dmg` or `Owlshot-macOS.zip` | macOS 14 Sonoma+, Apple Silicon & Intel |

The builds are not signed with a paid certificate. On Windows, SmartScreen may ask you to confirm ("More info → Run anyway"). On macOS, right-click the app and choose **Open** the first time.

**Verify your download:** every release includes `SHA256SUMS.txt`. Compare it with `Get-FileHash Owlshot.exe` (Windows PowerShell) or `shasum -a 256 Owlshot-macOS.dmg` (macOS). The built-in updater checks the SHA-256 digest that GitHub reports for each file and refuses a download that does not match.

### Highlights

- **Tiny footprint:** Windows idles in the tray at under 5 MB RAM. Heavy subsystems load only when needed.
- **Full annotation suite:**
  - Select / move / resize
  - Arrow, rectangle, pen, highlighter
  - Blur / pixelate
  - Text with a pill background, numbered step badges
  - Spotlight, magnifier
  - 1300+ emoji stamps
  - 12-colour palette with a custom colour option
  - Undo / redo
- **Dual-mode OCR:** *Quick OCR* copies the text straight to the clipboard; the *OCR Editor* lets you review and edit it. English and Turkish.
- **Pin to screen:** keep any capture floating on top.
- **Color picker** with HEX sampling.
- **Screen recording** to MP4 (H.264 + AAC) with system audio and microphone.
- **Global hotkeys**, fully customizable.
- **English / Turkish** UI, switchable at runtime.
- **Built-in auto-updater:** checks GitHub Releases and updates the app in place. Your settings are never touched.
- **Native and zero-dependency:** Win32 / Direct2D on Windows, AppKit / ScreenCaptureKit / Vision on macOS. No third-party libraries.

### Build from source

**Windows** (`windows/`): Visual Studio 2022 (MSVC, C++20) and CMake.

```bat
cd windows
build.cmd
```

`build.cmd` builds the Release configuration, runs `Owlshot.exe --selftest all`, and starts the app. Output: `windows\build\Release\Owlshot.exe`.

**macOS** (`macos/`): Xcode command line tools, Swift 5.10+, macOS 14+.

```sh
cd macos
scripts/build_app.sh
```

Produces a universal (arm64 + x86_64) `build/Owlshot.app`, plus `Owlshot-macOS.dmg` and `Owlshot-macOS.zip`.

Pushing a `v*` tag makes GitHub Actions (`.github/workflows/build-all.yml`) build and test both apps and publish a release.

---

## Türkçe

**Owlshot** — Windows (C++) ve macOS (Swift) için hafif, yerel, çapraz platform ekran görüntüsü, işaretleme ve OCR aracı.

### İndirme

En güncel sürüm **[Releases → Latest](https://github.com/byr3xh4/owlshot/releases/latest)** sayfasında:

| Platform | Dosya | Gereksinim |
|---|---|---|
| Windows | `Owlshot.exe` (tek dosya, kurulumsuz) | Windows 10 2004+ / Windows 11, x64 |
| macOS | `Owlshot-macOS.dmg` veya `Owlshot-macOS.zip` | macOS 14 Sonoma+, Apple Silicon ve Intel |

Uygulama ücretli bir sertifikayla imzalı değil. Windows'ta SmartScreen onay isteyebilir ("Ek bilgi → Yine de çalıştır"). macOS'ta ilk açılışta uygulamaya sağ tıklayıp **Aç**'ı seçin.

**İndirdiğiniz dosyayı doğrulayın:** her sürümde bir `SHA256SUMS.txt` dosyası bulunur. Bu dosyayı `Get-FileHash Owlshot.exe` (Windows PowerShell) veya `shasum -a 256 Owlshot-macOS.dmg` (macOS) çıktısıyla karşılaştırın. Dahili güncelleyici, GitHub'ın her dosya için bildirdiği SHA-256 özetini denetler ve eşleşmeyen bir indirmeyi reddeder.

### Öne çıkanlar

- **Çok düşük bellek kullanımı:** Windows'ta tepside boşta 5 MB'ın altında RAM kullanır. Ağır bileşenler yalnızca gerektiğinde yüklenir.
- **Eksiksiz işaretleme araçları:**
  - Seç / taşı / boyutlandır
  - Ok, dikdörtgen, kalem, vurgulayıcı
  - Bulanıklaştır / pikselleştir
  - Hap arka planlı metin, numaralı adım rozetleri
  - Spot ışığı, büyüteç
  - 1300+ emoji damgası
  - Özel renk seçeneğiyle 12 renkli palet
  - Geri al / yinele
- **Çift modlu OCR:** *Hızlı OCR* metni doğrudan panoya kopyalar; *OCR Düzenleyici* metni gözden geçirip düzenlemenizi sağlar. Türkçe ve İngilizce.
- **Ekrana sabitleme:** görüntüleri her zaman üstte tutun.
- **Renk seçici:** HEX renk kodunu alır.
- **Ekran kaydı:** sistem sesi ve mikrofonla MP4 (H.264 + AAC).
- **Genel kısayol tuşları:** tamamen özelleştirilebilir.
- **Türkçe / İngilizce arayüz:** uygulama açıkken değiştirilebilir.
- **Dahili otomatik güncelleyici:** GitHub Releases'i denetler ve uygulamayı yerinde günceller. Ayarlarınıza dokunulmaz.
- **Yerel ve bağımlılıksız:** Windows'ta Win32 / Direct2D, macOS'ta AppKit / ScreenCaptureKit / Vision. Üçüncü taraf kütüphane yok.

### Kaynaktan derleme

**Windows** (`windows/`): Visual Studio 2022 (MSVC, C++20) ve CMake.

```bat
cd windows
build.cmd
```

`build.cmd` Release yapılandırmasını derler, `Owlshot.exe --selftest all` testlerini çalıştırır ve uygulamayı başlatır. Çıktı: `windows\build\Release\Owlshot.exe`.

**macOS** (`macos/`): Xcode komut satırı araçları, Swift 5.10+, macOS 14+.

```sh
cd macos
scripts/build_app.sh
```

Evrensel (arm64 + x86_64) `build/Owlshot.app` ile birlikte `Owlshot-macOS.dmg` ve `Owlshot-macOS.zip` dosyalarını üretir.

Bir `v*` tag'i push edildiğinde GitHub Actions (`.github/workflows/build-all.yml`) iki uygulamayı da derleyip test eder ve bir sürüm yayınlar.

---

## License / Lisans

Released under the [MIT](LICENSE) License. · [MIT](LICENSE) lisansı ile yayınlanmıştır.

## Disclaimer / Sorumluluk reddi

**EN:** Owlshot is provided "AS IS", without warranty of any kind, express or implied. The authors are not liable for any claim, damages or data loss arising from its use. See [LICENSE](LICENSE) for the full terms.

**TR:** Owlshot "OLDUĞU GİBİ" sunulur; açık ya da örtük hiçbir garanti verilmez. Yazarlar, kullanımından doğan hiçbir talep, zarar veya veri kaybından sorumlu tutulamaz. Tüm koşullar için [LICENSE](LICENSE) dosyasına bakın.
