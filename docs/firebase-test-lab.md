# Firebase Test Lab: bukti runtime Android arm64 fisik

Jalur ini menjalankan 46 tier A test cases yang sama di dalam proses
app (JNI) pada device fisik arm64 di Firebase Test Lab. Semua sudah
siap. Project Firebase pemilik sudah dibuat: project ID
`midnight-kvm-otter-lab`, plan Spark gratis, Analytics mati, tanpa
billing. Yang belum ada hanya service account/auth untuk CI.
**Jangan kirim password, token, atau file kredensial lewat chat.**
Kredensial hanya dimasukkan ke GitHub Secrets/Variables atau terminal
pemilik sendiri.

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
- Workflow `.github/workflows/firebase-test-lab.yml` (manual dispatch;
  push ke branch `firebase-test-lab` hanya build + smoke x86_64):
  build APK arm64-v8a dan x86_64, cek isi APK (ABI tunggal, ELF
  machine, alignment 16 KB), upload artifact, smoke test
  instrumentation yang sama di emulator KVM x86_64, dan job Test Lab
  yang hanya jalan bila `run_test_lab=true` dan konfigurasi lengkap.
- Smoke x86_64 hanya membuktikan harness-nya bekerja. Itu **bukan**
  bukti runtime arm64.

## Langkah pemilik (sekali saja)

1. Project sudah dibuat pemilik: **Project ID
   `midnight-kvm-otter-lab`**, plan Spark gratis (5 test run physical
   per hari), Analytics mati, tanpa billing. Workflow memakai ID ini
   sebagai default; variable `FIREBASE_PROJECT_ID` hanya perlu diisi
   bila project diganti.
2. Enable API di project itu:

   ```bash
   gcloud services enable testing.googleapis.com toolresults.googleapis.com \
     --project <PROJECT_ID>
   ```

3. Pilih cara auth CI. Yang dianjurkan: **Workload Identity
   Federation** (tanpa file kunci):
   - Buat service account, misalnya `dobby-test-lab@<PROJECT_ID>.iam.gserviceaccount.com`.
   - Buat bucket Cloud Storage sendiri untuk hasil, misalnya
     `gs://<PROJECT_ID>-test-lab-results`, supaya tidak perlu role
     Editor yang luas.
   - Beri service account role `roles/cloudtestservice.testAdmin`
     dan `roles/firebase.analyticsViewer` di project, plus izin
     menulis ke bucket hasil.
   - Buat Workload Identity Pool + provider OIDC untuk GitHub
     (`https://token.actions.githubusercontent.com`), batasi ke repo
     `kucingmore4-debug/midnight-kvm-otter-lab`, dan beri principal
     federasinya `roles/iam.workloadIdentityUser` pada service
     account di atas.
   - Di GitHub repo, isi **Variables** (Settings → Secrets and
     variables → Actions → Variables):
     - `FIREBASE_PROJECT_ID` = `midnight-kvm-otter-lab` (opsional,
       sudah jadi default workflow)
     - `GCP_WORKLOAD_IDENTITY_PROVIDER` = `projects/<PROJECT_NUMBER>/locations/global/workloadIdentityPools/<POOL>/providers/<PROVIDER>`
     - `GCP_SERVICE_ACCOUNT` = email service account
     - `FIREBASE_RESULTS_BUCKET` = nama bucket hasil (tanpa `gs://`)
4. Alternatif cepat (kurang dianjurkan): buat JSON key service
   account, simpan sebagai GitHub **Secret**
   `GCP_SERVICE_ACCOUNT_JSON`, dan isi variable
   `FIREBASE_PROJECT_ID`. Tanpa bucket sendiri, service account butuh
   `roles/editor` untuk bucket hasil default. Hapus/rotate key setelah
   selesai. Sekali lagi: jangan tempel isi key di chat.

## Verifikasi device sebelum run pertama

Katalog device berubah-ubah; jangan percaya default membabi buta.
Dari terminal pemilik yang sudah login `gcloud`:

```bash
gcloud firebase test android models list --project <PROJECT_ID>
gcloud firebase test android models describe shiba --project <PROJECT_ID>
```

Pastikan output `describe` menunjukkan device physical, ABI arm64,
dan API level yang dipilih workflow (default `model=shiba`,
`version=36` dari contoh dokumentasi resmi). Kalau tidak tersedia,
pilih model physical arm64 lain dari daftar dan pakai sebagai input
workflow. Tidak ada device 16 KB yang terdokumentasi; page size
sebenarnya tercatat di log hasil test.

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
  --project <PROJECT_ID> \
  --type instrumentation \
  --app dobby-firebase-app-arm64-v8a.apk \
  --test dobby-firebase-test-arm64-v8a.apk \
  --device model=shiba,version=36,locale=en,orientation=portrait \
  --timeout 10m \
  --num-flaky-test-attempts 0 \
  --no-auto-google-login \
  --results-bucket <BUCKET> \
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

- Spark: gratis, 5 run physical + 10 run virtual per hari per
  project. Matrix multi-device dan rerun flaky menghabiskan kuota
  lebih cepat; workflow ini sengaja satu device, tanpa rerun.
- Blaze: 30 menit physical + 60 menit virtual gratis per hari, lalu
  $5/jam physical dan $1/jam virtual, dihitung per menit eksekusi
  test saja. Bucket hasil sendiri juga kena biaya storage kecil.
- Matikan risiko biaya: tetap di Spark untuk bukti ini, atau di Blaze
  pasang budget alert dan hapus billing account/project setelah
  selesai. Jangan upgrade plan hanya untuk satu run.
