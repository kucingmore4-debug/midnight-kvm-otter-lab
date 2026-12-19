# Firebase Test Lab research

Accessed 2026-12-19. Sources are official Firebase, Google Cloud, and
Android Developers documentation only. This prepares a physical arm64
runtime proof for the native tier A cases; no Test Lab run has happened
yet because that needs the owner's Firebase/Google Cloud project.

## Service status and migration

- Firebase Test Lab is deprecated and replaced by Developer Device
  Platform (DDP) on Google Cloud. Test execution on Test Lab is
  supported until **2027-09-30**; after that date the Test Lab console
  and APIs are shut down. The `gcloud firebase test android run`
  reference is likewise marked deprecated with the same date.
- Android Device Streaming is not deprecated; it is a DDP feature.
- DDP pricing matches Test Lab until 2027-04-30, then moves to a new
  pay-per-use plus per-device slot model. Unlike Test Lab, DDP
  requires billing to be enabled on the project.
- DDP Device Run is in Preview via `gcloud beta device-run`, supports
  Android instrumentation on physical and virtual devices, test-APK-only
  instrumentation, a 3-hour instrumentation shard timeout (vs the
  45-minute Test Lab physical cap), built-in C++ binary execution, and
  richer artifacts (`dumpsys`, `bugreport`).

Implication: Test Lab is fine for a short-term arm64 proof, but CI
should stay easy to move to `gcloud beta device-run`.

Sources:

- https://firebase.google.com/docs/test-lab/migrate-faq
- https://cloud.google.com/sdk/gcloud/reference/firebase/test/android/run
- https://docs.cloud.google.com/developer-device-platform/migrate

## Quota and pricing

Testing quota is per project, shared across test types and matrices.

| Plan | Physical | Virtual | Overage |
| --- | --- | --- | --- |
| Spark (no cost) | 5 test runs/day | 10 test runs/day, 15 total/day max | none; wait or upgrade |
| Blaze | 30 no-cost test minutes/day | 60 no-cost test minutes/day | $5/hour per physical device, $1/hour per virtual device |

- Blaze bills per minute rounded up, for test execution time only;
  app install and result collection are not billed.
- Flaky reruns (`--num-flaky-test-attempts`) consume quota/billing
  like normal executions, as do multi-device matrices and sharding.
- Cloud API quota: Cloud Testing API 10,000,000 calls/day; Cloud Tool
  Results API 200,000 calls/day.
- Android Device Streaming: 30 no-cost minutes/project/month on Spark
  and Blaze; Blaze then charges 15 cents per additional minute.

Sources:

- https://firebase.google.com/docs/test-lab/usage-quotas-pricing
- https://firebase.google.com/pricing
- https://developer.android.com/studio/run/android-device-streaming

## Instrumentation tests

- Instrumentation tests upload an **app APK and a test APK** and run
  under AndroidJUnitRunner (Espresso/UI Automator are the documented
  frameworks; the runner is what Test Lab parses results from).
  Orchestrator is supported via `--use-orchestrator`.
- `--timeout` defaults to 15m; maximum 45m on physical devices and
  60m on virtual devices, excluding device preparation/cleanup.
- `--device` dimensions are `model`, `version`, `locale`,
  `orientation`; repeat the flag for multiple devices. Do not mix with
  the legacy dimension flags.
- `--app`/`--test` accept local paths or `gs://`; `--app` also accepts
  `.aab`.
- Useful flags: `--results-bucket`, `--results-dir` (must be unique
  per test matrix), `--results-history-name`, `--directories-to-pull`,
  `--additional-apks`, `--environment-variables`, `--test-targets`,
  `--num-flaky-test-attempts` (max 10), `--record-video` /
  `--no-record-video`, `--network-profile` (physical only), `--async`,
  `--client-details matrixLabel=...`, `--no-auto-google-login`
  (automatic Google sign-in is on by default).
- Exit codes: 0 all passed, 10 some test cases failed, 15 results
  inconclusive, 18 incompatible dimensions, 19 cancelled, 20
  infrastructure error, 1 general failure, 2 bad arguments.
- Results: terminal summary plus a Firebase console matrix link; per
  execution, test case list, execution log including logcat,
  screenshots, and video; physical devices also return performance
  metrics. Detailed results stay in a Cloud Storage bucket for 90
  days by default; use `--results-bucket` for longer retention.
- Partial results ("Expected x tests, received y") usually mean Test
  Lab could not parse AndroidJUnitRunner start/end markers from logcat,
  e.g. timeout, crash, a custom runner, or excessive logcat. That is
  why this repo uses the real AndroidJUnitRunner and keeps per-case
  JSON lines in logcat under the `DobbyFirebase` tag.

Example:

```bash
gcloud firebase test android models list
gcloud firebase test android models describe shiba

gcloud firebase test android run \
  --type=instrumentation \
  --app=dobby-firebase-app-arm64-v8a.apk \
  --test=dobby-firebase-test-arm64-v8a.apk \
  --device=model=shiba,version=36,locale=en,orientation=portrait \
  --timeout=10m \
  --num-flaky-test-attempts=0 \
  --no-auto-google-login \
  --results-dir=arm64-runtime/<unique-run-id>
```

Sources:

- https://firebase.google.com/docs/test-lab/android/instrumentation-test
- https://firebase.google.com/docs/test-lab/android/command-line
- https://cloud.google.com/sdk/gcloud/reference/firebase/test/android/run
- https://firebase.google.com/docs/test-lab/analyzing-results
- https://firebase.google.com/docs/test-lab/troubleshooting

## Devices: physical arm64, virtual ARM, 16 KB

The catalog is dynamic; official docs do not publish a static model
table. The supported way to lock a target is live:

```bash
gcloud firebase test android models list
gcloud firebase test android models describe MODEL_ID
gcloud firebase test android versions list
gcloud firebase test android list-device-capacities
```

- `models list` gives the `MODEL_ID` used as `--device model=...` and
  supported OS versions; `reduced_stability` marks flaky devices.
- `models describe` shows brand, manufacturer, supported API levels,
  **supported ABI**, and physical/virtual. This is the official way to
  confirm a target is really arm64 before spending a run.
- Capacity is High/Medium/Low; Low devices can queue for a long time.
  Deprecated devices remain at least one month before removal.
- Model ids named in official docs, as examples only, not availability
  guarantees: `model=shiba,version=36` (physical example in the DDP
  migration guide) and `model=MediumPhone.arm,version=32` (virtual
  ARM example; `*.arm` virtual devices run on Arm hosts). The workflow
  in this repo defaults to `shiba` / version 36 and prints the live
  model list before running; verify with `models describe` first.
- Android Device Streaming lists current Pixel and partner devices,
  but that catalog is not automatically the instrumentation catalog.
- **16 KB page size:** no Test Lab/DDP documentation found mentions a
  16 KB device or model. Do not claim one exists. The harness logs
  `page_size` from inside the test (`run_start` JSON) so the actual
  device page size is recorded either way.

Sources:

- https://firebase.google.com/docs/test-lab/android/available-testing-devices
- https://firebase.google.com/docs/test-lab/android/command-line
- https://docs.cloud.google.com/developer-device-platform/device-run/migrate/migration-skill
- https://developer.android.com/studio/run/android-device-streaming

## APIs, IAM, and CI authentication

- Enable **Cloud Testing API** (`testing.googleapis.com`) and **Cloud
  Tool Results API** (`toolresults.googleapis.com`) on the project.
  DDP migration later needs `devicerun.googleapis.com`.
- IAM has two very different paths:
  - Default Firebase results bucket (no `--results-bucket`): the
    principal running tests must have `roles/editor` on the project.
    Broad; avoid if possible.
  - Your own results bucket (`--results-bucket`): running tests needs
    `roles/cloudtestservice.testAdmin` plus
    `roles/firebase.analyticsViewer`; viewing results needs
    `roles/cloudtestservice.testViewer` plus
    `roles/firebase.analyticsViewer`. Verify bucket IAM explicitly;
    docs also mention `storage.objects.create` errors when bucket
    permission is missing, without naming an extra predefined role.
- Workload Identity Federation lets GitHub Actions exchange its OIDC
  token for short-lived Google Cloud credentials, avoiding service
  account keys. The job needs `permissions: id-token: write` and
  `contents: read`; the federated principal needs
  `roles/iam.workloadIdentityUser` on the service account, ideally
  restricted to this repository with an attribute condition.
- With WIF there is no key secret to store; the provider resource name
  and service account email are configuration identifiers (GitHub
  variables). The legacy path stores a JSON key as a CI secret and
  activates it with `gcloud auth activate-service-account`; Google
  documents the risk of long-lived keys, so WIF is preferred.

Sources:

- https://firebase.google.com/docs/test-lab/android/continuous
- https://firebase.google.com/docs/test-lab/android/iam-permissions-reference
- https://docs.cloud.google.com/iam/docs/workload-identity-federation-with-deployment-pipelines

## Native code on physical devices

- Physical devices are real production devices in Google data centers.
  Instrumentation runs the uploaded app/test APKs on them under the
  standard runner.
- Native libraries follow normal Android ABI packaging: arm64 code in
  `lib/arm64-v8a/`. An arm64 runtime proof requires the arm64 `.so`
  files to actually be in the installed APKs; this repo's APK checker
  enforces ABI, ELF machine, stored entries, and 16 KB load alignment.
- `firebase.test.lab` system property can be read to detect Test Lab.
- Network: Test Lab source IP ranges are documented for backend
  allowlisting; `--network-profile` works on physical devices only;
  Test Lab does not work with VPC-SC. No general internet/DNS guarantee
  is documented, so tests must not depend on external network.
- No official statement was found that physical devices are rooted or
  that shell/root access is available to instrumentation runs. Do not
  depend on root, `su`, or privileged shell. This harness needs none.
- No explicit official statement supports or restricts JNI in
  instrumentation APKs; it loads as on a normal physical device when
  the ABI matches, which is an inference from the execution model, not
  a written guarantee.

Sources:

- https://firebase.google.com/docs/test-lab/
- https://firebase.google.com/docs/test-lab/android/command-line
- https://firebase.google.com/docs/test-lab/android/instrumentation-test
- https://firebase.google.com/docs/test-lab/troubleshooting
- https://developer.android.com/games/optimize/64-bit
