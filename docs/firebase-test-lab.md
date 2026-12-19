# Firebase Test Lab: bukti runtime Android arm64 fisik

Jalur ini menjalankan 46 tier A test cases yang sama di dalam proses
app (JNI) pada device fisik arm64 di Firebase Test Lab. Semua sudah
siap. Project Firebase pemilik sudah dibuat: project ID
`midnight-kvm-otter-lab`, plan Spark gratis, Analytics mati, tanpa
billing. API dan auth CI keyless sudah disetup (detail di bawah),
tetapi bucket hasil belum bisa dibuat tanpa billing. **Jangan kirim
password, token, atau file kredensial lewat chat.** Tidak ada service
account key yang dibuat; workflow memakai Workload Identity
Federation.

Catatan penting: Firebase Test Lab deprecated dan berhenti
2027-09-30, digantikan Developer Device Platform. Untuk bukti
jangka pendek jalur ini sah; detailnya di
`docs/research/firebase-test-lab.md`.

## Yang sudah disiapkan repo

- App APK + instrumentation test APK arm64-v8a (minSdk 26,
  targetSdk 35), berisi `libdobby.so`, runner JNI, dan fixture libs.
  Test-nya satu method JUnit (`TierATest.tierA46Cases`) di bawah
  AndroidJUnitRunner; 46 kasus native jalan fork-isolated seperti
  tier A, hasil per kasus berupa baris JSON di logcat tag
  `DobbyFirebase`, termasuk `abi`, `api`, dan `page_size` device.
- Workflow `.github/workflows/firebase-test-lab.yml` (manual dispatch
  saja):
  build APK arm64-v8a dan x86_64, cek isi APK (ABI tunggal, ELF
  machine, alignment 16 KB), upload artifact, smoke test
  instrumentation yang sama di emulator KVM x86_64, dan job Test Lab
  yang hanya jalan bila `run_test_lab=true` dan konfigurasi lengkap.
- Smoke x86_64 hanya membuktikan harness-nya bekerja. Itu **bukan**
  bukti runtime arm64.

## Status setup pemilik (sudah dilakukan 2026-12-19)

- Project ID `midnight-kvm-otter-lab`, Spark gratis, Analytics mati,
  tanpa billing account.
- API aktif: `testing.googleapis.com`, `toolresults.googleapis.com`,
  `iamcredentials.googleapis.com`, `sts.googleapis.com`.
- Service account `ftl-ci@midnight-kvm-otter-lab.iam.gserviceaccount.com`
  dengan `roles/cloudtestservice.testAdmin` dan
  `roles/serviceusage.serviceUsageConsumer`. Tidak ada JSON key.
- Workload Identity provider
  `projects/97800140010/locations/global/workloadIdentityPools/github/providers/github`,
  dibatasi ke repo `kucingmore4-debug/midnight-kvm-otter-lab`, dengan
  binding `roles/iam.workloadIdentityUser` ke service account di atas.
- Workflow memakai project/provider/service account itu sebagai
  default non-secret. Variable GitHub hanya diperlukan untuk
  mengganti nilai: `FIREBASE_PROJECT_ID`,
  `GCP_WORKLOAD_IDENTITY_PROVIDER`, `GCP_SERVICE_ACCOUNT`, dan
  `FIREBASE_RESULTS_BUCKET` bila bucket tersedia.
- Bucket hasil `gs://ftl-results-97800140010` **gagal dibuat** karena
  billing account tidak ada. Keputusan pemilik: **tetap Spark dan coba
  tanpa bucket sendiri dulu**. Workflow tidak mensyaratkan bucket
  custom dan menjalankan `gcloud` tanpa `--results-bucket`, memakai
  bucket default Test Lab. Risikonya: service account custom
  `ftl-ci@...` bisa ditolak `storage.objects.create` pada bucket
  default (dokumentasi resmi mensyaratkan `roles/editor` untuk bucket
  default). Kegagalan seperti itu adalah blocker IAM, bukan hasil
  test.
- Jalur CI default-bucket sudah dicoba pada run 50441694028
  (2026-12-19): auth WIF berhasil, katalog mengonfirmasi `shiba`
  Pixel 8 physical arm64-v8a API 34/35/36, tetapi upload APK ditolak
  `storage.objects.create` pada bucket default untuk service account
  custom. Tidak ada test device yang berjalan.
- Fallback Spark berikutnya: unduh artifact
  `firebase-apks-arm64-v8a` dari workflow, lalu di Firebase Console
  project `midnight-kvm-otter-lab` buka Test Lab, buat instrumentation
  test, upload `dobby-firebase-app-arm64-v8a.apk` sebagai app APK dan
  `dobby-firebase-test-arm64-v8a.apk` sebagai test APK, pilih satu
  device physical arm64/API yang tersedia, dan jalankan. Baca logcat
  tag `DobbyFirebase` dari hasil matrix seperti jalur CI.
- Blaze/billing **bukan** rekomendasi default. Itu hanya opsi terakhir
  bila jalur CI default-bucket dan upload manual Console sama-sama
  gagal di Spark; saat itu baru buat bucket sendiri dan isi variable
  `FIREBASE_RESULTS_BUCKET`.

## Verifikasi device sebelum run pertama

Katalog device berubah-ubah; jangan percaya default membabi buta.
Dari terminal pemilik yang sudah login `gcloud`:

```bash
gcloud firebase test android models list --project midnight-kvm-otter-lab
gcloud firebase test android models describe shiba --project midnight-kvm-otter-lab
```

Pastikan output `describe` menunjukkan device physical, ABI arm64,
dan API level yang dipilih workflow. Pada 2026-12-19 katalog live
mengonfirmasi default `model=shiba` (Pixel 8, physical, arm64-v8a,
API 34/35/36). Katalog juga punya virtual ARM `MediumPhone.arm` dan
`MediumPhone_ps16k.arm` 16 KB (API 36/37 preview), tetapi bukti yang
dicari adalah device physical; page size sebenarnya tercatat di log
hasil test.

## Menjalankan

Lewat GitHub Actions: buka workflow **Firebase Test Lab (arm64
physical)**, Run workflow, isi `run_test_lab=true`, sesuaikan
`device_model`/`device_version` bila perlu. Job akan build APK,
menampilkan daftar model, lalu menjalankan satu run physical dengan
timeout test 10 menit (batas keras job 45 menit). Satu run = satu
kuota physical Spark.

Manual dari terminal pemilik, memakai APK dari artifact workflow:

```bash
gcloud firebase test android run \
  --project midnight-kvm-otter-lab \
  --type instrumentation \
  --app dobby-firebase-app-arm64-v8a.apk \
  --test dobby-firebase-test-arm64-v8a.apk \
  --device model=shiba,version=36,locale=en,orientation=portrait \
  --timeout 10m \
  --num-flaky-test-attempts 0 \
  --no-auto-google-login \
  # tambahkan --results-bucket <BUCKET> hanya bila bucket sudah ada \
  --results-dir dobby-arm64-$(date +%s)
```

## Membaca hasil

- Exit code gcloud: 0 lulus, 10 ada test gagal, 15 tidak konklusif,
  20 error infrastruktur.
- Link matrix di output membuka Firebase Console: status per test,
  logcat, screenshot, video. Cari tag `DobbyFirebase` di logcat:
  baris `run_start` (abi/api/page_size), 46 baris `case` JSON, dan
  `run_end` dengan `selected/pass/fail/crash`.
- Bukti arm64 yang sah: `run_start` menunjukkan `"abi":"arm64-v8a"`,
  `run_end` menunjukkan `selected=46, pass=46, fail=0, crash=0`, di
  device physical dari katalog. Simpan link matrix + logcat ke
  `docs/PROGRESS.md` dan perbarui `docs/LIMITATIONS.md`.
- Hasil detail tersimpan 90 hari di bucket; unduh logcat bila mau
  bukti permanen di repo.

## Kuota dan biaya

- Spark: kuota test-nya 5 run physical + 10 run virtual per hari per
  project, tetapi itu tidak otomatis berarti jalur `gcloud`/CI gratis
  penuh: pembuatan bucket hasil di project ini gagal tanpa billing,
  dan bucket default mungkin butuh role yang tidak dimiliki service
  account CI. Matrix multi-device dan rerun flaky menghabiskan kuota
  lebih cepat; workflow ini sengaja satu device, tanpa rerun.
- Blaze: 30 menit physical + 60 menit virtual gratis per hari, lalu
  $5/jam physical dan $1/jam virtual, dihitung per menit eksekusi
  test saja. Bucket hasil sendiri juga kena biaya storage kecil.
- Matikan risiko biaya: tetap Spark, coba default bucket lewat CI,
  lalu fallback upload manual Firebase Console. Blaze hanya opsi bila
  dua jalur Spark itu gagal, dan hanya dengan keputusan eksplisit
  pemilik; bila dipakai, pasang budget alert dan satu device tanpa
  rerun.
