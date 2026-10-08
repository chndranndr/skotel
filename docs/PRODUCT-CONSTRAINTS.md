# Batasan produk yang disepakati

- Platform MVP: tablet Android; perangkat uji utama [Samsung Galaxy Tab S8 (11 inci, Wi-Fi), SM-X700](https://www.samsung.com/uk/support/model/SM-X700NZSAEUA/). Versi Android yang terpasang dan performa audio harus diperiksa pada perangkat sebenarnya.
- Kompatibilitas: bahasa, alur penggunaan, dan seluruh fitur musik internal dari versi Strudel acuan; perbedaan suara kecil dapat diterima, fitur musik internal yang hilang tidak dapat diterima.
- Penggunaan awal: offline.
- Playback: tetap berjalan ketika aplikasi masuk background atau layar dikunci.
- Distribusi: open-source.
- Editor: reuse editor Strudel dalam WebView lokal diperbolehkan.
- Input tablet: keyboard layar harus cukup untuk menggunakan aplikasi; shortcut keyboard fisik tetap didukung.
- Aset offline: hanya sample yang benar-benar dibundel atau diimpor dan tervalidasi yang boleh ditampilkan sebagai tersedia; sample yang hilang/incomplete tidak boleh muncul di daftar/saran dan pemanggilan langsungnya harus memberi error. Kelengkapan seluruh profil sample Strudel bukan syarat paket bawaan M2; gap dan isu lisensinya tetap dicatat. Bank komunitas boleh diimpor lokal dan dipetakan ke alamat sumber aslinya agar kode tidak perlu diedit.
- Audio: seluruh output audio MVP harus melalui backend C++; Web Audio tidak digunakan sebagai fallback bagi fitur yang belum dipindahkan.
- Cakupan MVP: seluruh pattern, sampler, synth, efek, dan visual feedback editor. MIDI, OSC, dan visual Hydra ditunda ke tahap berikutnya.
- Update gagal: syntax error, aset yang belum tersedia, atau evaluasi yang macet tidak mengganti kode aktif; musik terakhir yang berhasil tetap berjalan dan error ditampilkan pada draft.
- Penyimpanan: draft terbaru dan kode aktif disimpan sebagai dua keadaan berbeda dan dapat dipulihkan setelah aplikasi ditutup.
- Library lokal: pengguna dapat menyimpan beberapa karya bernama, dengan autosave serta impor/ekspor kode sebagai file teks; satu karya aktif untuk playback.
- Berpindah karya: membuka karya B ketika karya A dimainkan hanya mengganti isi editor; A tetap dimainkan sampai B berhasil diaktifkan melalui Update. Pergantian kode aktif tidak mereset posisi musik.
- Gangguan playback: panggilan yang mengambil audio atau headphone yang dicabut membuat playback pause; melanjutkan playback memerlukan tindakan pengguna.
- Pause: posisi musik ikut berhenti dan dipertahankan; playback dilanjutkan dari posisi saat pause.
- Play setelah mengedit saat pause: evaluasi draft yang terlihat; jika berhasil, playback dilanjutkan dari posisi musik yang disimpan. Jika gagal, playback tetap pause dan error ditampilkan; kode terakhir yang sukses tersedia untuk pemulihan.
- Membuka ulang aplikasi: draft terakhir ditampilkan; Play mengevaluasi kode yang terlihat di editor, kode terakhir yang sukses tersedia untuk pemulihan, dan musik tidak menyala otomatis.

## Arsitektur

Strudel JS dipertahankan untuk bahasa dan pattern, editor Strudel dapat berjalan dalam WebView lokal, dan backend audio menggunakan C++. Playback harus hidup terpisah dari lifecycle editor. Desain dikonfirmasi pengguna; pembuktian integrasi dimulai dengan runtime QuickJS-NG, sebelum menyatakan runtime tersebut memenuhi kompatibilitas penuh.

## Bukti teknis dan validasi berikutnya

- [Scheduler Strudel](https://codeberg.org/uzu/strudel/raw/branch/main/packages/core/cyclist.mjs) menerima clock, timer, dan output yang dapat diganti. Ini memberi titik integrasi, tetapi bukan bukti kompatibilitas Android atau QuickJS.
- [QuickJS](https://bellard.org/quickjs/quickjs.html) menjadi basis runtime embedded pada pembuktian awal. Bundle bahasa/pattern telah dijalankan dengan QuickJS-NG dan audio synth dasar C++ pada host; ini belum membuktikan kesetaraan semua fitur. Status build, pemeriksaan, dan batas pembuktian tersedia di [Build status and verification](BUILD-STATUS.md).
- Penggantian audio mencakup sampler, synth, efek, modulasi, mixing/orbit, dan soundfont. [Implementasi worklet Strudel](https://codeberg.org/uzu/strudel/raw/branch/main/packages/superdough/worklets.mjs) dan [binding soundfont](https://codeberg.org/uzu/strudel/raw/branch/main/packages/soundfonts/sfumato.mjs) menjadi acuan perilaku.
- Versi paket terpublikasi dan upstream main berbeda; sumber dikunci pada snapshot di bawah dan dependency bundle dicatat dalam lockfile.
- Snapshot acuan untuk pembuktian dikunci pada [Strudel c57320a2dea420c319ef66ce9af3e2b7c46479ba](https://codeberg.org/uzu/strudel/src/commit/c57320a2dea420c319ef66ce9af3e2b7c46479ba). Runtime pembuktian menggunakan [QuickJS-NG v0.13.0, dec012362bd93876449f3ecff4f835b2eba89bab](https://github.com/quickjs-ng/quickjs/tree/dec012362bd93876449f3ecff4f835b2eba89bab); kesetaraan seluruh fitur tetap harus diuji.

## Langkah awal implementasi setelah konfirmasi desain

1. Kunci snapshot Strudel beserta paket yang sesuai, lalu inventarisasi seluruh fitur musik internal dan contoh kode pembanding.
2. Buktikan bahasa, evaluasi pattern, scheduler, dan posisi kode untuk visual feedback dapat berjalan melalui runtime JS embedded, terpisah dari WebView. Runtime JS dan proses evaluasi tidak berjalan di callback audio.
3. Hubungkan event musik ke backend C++ dan uji alur tersebut pada SM-X700, termasuk penggunaan offline serta playback ketika layar dikunci. Bukti awal dengan sebagian suara hanya memvalidasi jalur integrasi, belum memenuhi MVP.
4. Lengkapi sampler, synth, efek, modulasi, mixing/orbit, dan soundfont sesuai inventaris. Bandingkan event, waktu, parameter, dan perilaku audio dengan snapshot acuan; perbedaan suara kecil dapat diterima, fitur yang tidak tersedia gagal.
5. Verifikasi library, autosave dan pemulihan, impor aset, kegagalan Update, perpindahan karya, pause/resume, serta gangguan audio pada perangkat sebenarnya sebelum menyatakan MVP selesai.
