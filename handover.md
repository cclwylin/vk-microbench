# vk-microbench 維護交接

**下一步是用目標 simulator 跑主題 01 的四組對照，確認跨幀 VS、PS、CS 是否同時發射指令。** 已用 Mesa 26.2.2 驗證功能與擷取範圍，並記錄[單案執行時間](#mesa-2622-單案執行時間)。實際 overlap、瓶頸與效能仍待 simulator 的 cycle 資料判讀。

從 [README](README.md#fixed-workloads-for-simulator-captures) 查 CLI 和 manifest 欄位，從 [plan.md](plan.md#依硬體問題選測項) 按硬體問題挑主題。專案以單一 `main.cpp` 編譯，使用內嵌 SPIR-V 和離屏渲染，沒有 swapchain 或 present。

## 本次交付

- 以 `c106401` 為基準。`3c04828` 修正 P6 的加速結構更新、alpha 邊界與逐輪驗證。`f08ae3f` 加入擷取資訊、runner profiles、讀回檢查、P1 選用參數、批次比較與 CI。
- P0–P6 保留 **96 個主題、707 組固定設定**。選用的 `--boundaries` 可掃描 [P1 分支與記憶體](plan.md#p1-額外邊界掃描) 和 [P2 渲染路徑](plan.md#39-傳統-render-pass-與-dynamic-rendering)。
- 七份 runner 的 `full` 合計 707 案，`trace` 每題取第一案共 96 案，`smoke` 選 17 案。P0 的記憶體預設上限在 smoke 為 4 KiB，其餘為 16 MiB。每份 runner 只跑所屬階段。
- [單案與縮放](plan.md#ci-與-c-model-單案執行)可用執行檔的 `--profile smoke` 快速驗證，或用 runner 的 `--case NAME` 重現固定設定。原生 smoke 會關閉圖形計時。直接用 `--test stage --op cs` 可在只有 compute queue 的環境執行。

## 先驗證功能

以下命令從 repo 根目錄執行。需 C++17、CMake、Vulkan 1.3 以上的標頭、Vulkan loader 和 Python 3.8 以上。執行裝置測試另需可執行 shader 的 ICD 和驗證層。使用已提交的 shader 時不需安裝 GLSL 編譯器。

```sh
./regen_shaders.sh --check
cmake -S . -B build -DVK_MICROBENCH_DEVICE_TESTS=ON
cmake --build build -j2
```

用子 shell 隔離驗證環境。若有多套 ICD，在括號內把 `VK_DRIVER_FILES` 指向目標 Lavapipe 的 ICD JSON，並用 `vulkaninfo --summary` 核對 `driverInfo`。CI 使用 Ubuntu 套件，版本可能不同。Vulkan 1.0 路徑在裝置 UUID 查詢前會一併啟用可用的 `VK_KHR_external_fence_capabilities`，相容於 Ubuntu 24.04 的驗證層 1.3.275。

```sh
(
  set -e
  unset DISPLAY WAYLAND_DISPLAY WAYLAND_SOCKET
  export VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation
  export VK_LAYER_ENABLES=VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT
  ./build/vk-microbench --list-devices
  ctest --test-dir build -R '^capture-(headless|smoke)$' --output-on-failure --no-tests=error
)
```

`capture-headless` 檢查小型負載、參數覆寫、單案重現、錯誤結束碼及未啟用 surface／swapchain 擴充。Linux 與 Docker 都需 Vulkan loader 和可執行 shader 的 ICD，無需顯示伺服器。一般成功回傳 0，參數或驗證失敗回傳 1，缺少選用硬體功能時可能回傳 77。CI 會另外檢查驗證層的警告和錯誤。

完整回歸可在同一驗證環境執行 `ctest --test-dir build --output-on-failure`。要嚴格重現 **17/17** 並保留 manifest，在上述子 shell 內改跑以下命令。裝置不支援 RT 時，CTest smoke 允許跳過 P6，`--require-all` 會把跳過視為失敗。

```sh
checks=$(mktemp -d)
for suite in 0 1 2 3 4 5 6; do
  python3 tools/p$suite.py --profile smoke --run --verify --require-all \
    --strict-validation --timeout 90 --out "$checks" || exit 1
done
python3 tools/captures.py "$checks" > "$checks/index.csv"
echo "$checks"
```

`--strict-validation` 檢查驗證層輸出，須另行啟用該層。`--timeout` 以秒計算單一行程，包含啟動與讀回，預設不限時。逾時後先確認裝置恢復，再用新目錄重跑。慢速 simulator 可先縮小 `--max-kib` 或單獨指定 chase 的 `--steps`。不同工作量要分批比較。

## 擷取第一組跨幀對照

1. 在目標環境關閉功能驗證層，確認裝置與 capture 工具使用的 ICD。擷取時省略 `--verify`。直接執行無參數的 binary 會進入計時 sweep。固定負載請用 runner，手動跑 triangle、pixel 或 texel 時要加 `--fixed-passes 1`。
2. 執行下列命令列出四案。用 RenderDoc、gfxreconstruct 或 Carbon 擷取每案的完整行程，包含初始化與所有 queue submit。只有在工具已能攔截各子行程時，才直接在 runner 加上 `--run`。JSON 只記錄工作設定，Vulkan 呼叫需由擷取工具另存。

```sh
batch=$(mktemp -d)
python3 tools/p0.py --profile full --id 1 --out "$batch"
```

3. 先比 `01-after-trace` 和 `01-after-serial`，再比 `01-before-trace` 和 `01-before-serial`。每案 4 幀、每幀 32 次 shader 迭代。每對保持 CS 順序相同，serial 會在幀邊界加入執行 barrier。只用 `--profile trace` 會漏掉 serial 對照。
4. 工作區間由 `workload_submit` 起算，長度為 `workload_submits`，從 0 編號。實測 `01-after-trace` 的工作區間是 `[0,4)`。乾淨版 `submit_count=4`，加讀回後為 9。其他主題可能有前置上傳或一個 submit 包含多幀，有 `command_map` 時依它映射。
5. Simulator 的 `run_id` 沿用 JSON 的 `case_id`。將同一時脈域內的連續 issue 區間匯出成 CSV，幀從 0 起算，區間含起點、不含終點。最少欄位如下。

```csv
run_id,frame_id,submit_id,stage,core_id,begin_cycle,end_cycle
```

將四案放進 `issue.csv`，另將兩個 serial 案放進 `serial-issue.csv`。以下命令假設 JSON 都在 `$batch`。分析產生的摘要 JSON 請放在 manifest 目錄外。

```sh
python3 tools/overlap_cycles.py --serial serial-issue.csv > serial-check.csv
python3 tools/overlap_cycles.py issue.csv > overlap.csv
python3 tools/captures.py "$batch" --overlap overlap.csv > index.csv
```

先確認 serial 沒有跨幀亂序或重疊，再看 trace 中 PS(N) 與 VS／CS(N+1) 的 `overlap_cycles`。兩側都觀察到發射且交集大於 0，才算觀察到重疊。`N/A` 表示缺少一側活動。不同 stage pair 可能覆蓋同一批 cycle，不能直接加總。要判斷整批是否加速，還要比較 `batch_cycles`。

跨批次先核對裝置 UUID、原始驅動版本、啟用功能、SPIR-V 指紋與工作參數。固定同一批次內的 ID 唯一，兩批相同設定沿用同一 ID。若 CSV 額外提供 `workload_submit`，索引工具會核對它。

```sh
python3 tools/captures.py new --baseline old --overlap new.csv \
  --baseline-overlap old.csv > changes.csv
```

## 功能驗證紀錄

Linux Lavapipe，Mesa 26.2.2-2，LLVM 21.1.8，Khronos validation layer 1.4.309，開啟同步驗證。固定矩陣分批完成，支援讀回的項目才會做輸出比對。

| 階段 | 主題 | 通過／固定 | 尚需補測 |
|---|---|---:|---|
| P0 | 01–10 | 95/95 | |
| P1 | 11–29 | 196/196 | |
| P2 | 30–40 | 76/82 | 33 同 family 雙 queue、獨立 compute queue，37 獨立 transfer queue，共 6 案 |
| P3 | 41–56 | 90/90 | |
| P4 | 57–72 | 103/107 | 72 的 ETC2、ASTC LDR 各兩種取樣，共 4 案 |
| P5 | 73–88 | 106/106 | |
| P6 | 89–96 | 31/31 | 仍需在目標 RT 硬體或 simulator 複核 |
| **總計** | **01–96** | **697/707** | **10 案因裝置能力跳過** |

另已確認 smoke 17/17 和 trace 96/96。137 個內嵌模組均通過 `spirv-val`。Pixel 讀回檢查 RGBA8 的各通道。Overlap 會比對同一批各幀的圖像和 CS buffer，跨驅動浮點結果可能不同。這些 checksum 不能證明有跨幀重疊。

### 執行控制與無螢幕驗證

以 `26a4a35` 為基準，比對七份 runner 的完整指令參數和順序。full 707 案、trace 96 案、smoke 17 案，及 P1／P2 預設寬度的選用掃描均相同。另抽查 10 案未指定原生 profile 的 JSON，新舊版本內容一致。

Linux 清除顯示環境變數後執行 13 組指令，包含縮小的 VS、PS、CS、記憶體、跨幀和完整尺寸的不計時 Pixel。相同執行檔在 Docker 非 root、停用網路、無顯示伺服器的環境執行以下兩案，均通過讀回且結束碼為 0。兩邊各案的 JSON 除自行指定的 `case_id` 外一致。

```sh
./build/vk-microbench --profile smoke --test stage --op cs --verify --json cs.json
./build/vk-microbench --profile smoke --test pixel --verify --json pixel.json
```

在這台 Linux 主機上，單獨對三項圖形 smoke 合併執行、CS 驗證及 Pixel 驗證各設 `timeout 5s`，三次都回傳 0。這是行程逾時檢查，硬體或 C-model 的完成時間取決於實際環境。以 runner 的 `--timeout` 設定單案逾時，原生 `--profile smoke` 僅縮減預設工作量。若自動化原本傳入無效數字或與所選測項無關的尺寸選項，請依 `--help` 修正。

### 邊界測項回歸

```sh
python3 tools/p1.py --boundaries --id 18 --id 19 --run --verify --out memory-checks
python3 tools/p2.py --boundaries --run --verify --require-all --out render-checks
VK_MICROBENCH_REQUIRE_RENDERING=1 ctest --test-dir build -R '^capture-rendering$' --output-on-failure
```

Mesa 26.2.2 搭配同步驗證已通過以下功能檢查。分支比例按邏輯寬度分目錄，固定清單與選用掃描分批記錄。

| 項目 | 通過／執行 | 判讀 |
|---|---:|---|
| 14 分支比例 | 129/129 | 邏輯寬度 4、8、16、32、64，兩個端點都包含 |
| 18 shared stride | 34/34 | 0–33 words，含原清單的 8 案 |
| 19 同址原子操作 | 128/128 | shared 和 SSBO 各掃 1–64，含非整除尾組 |
| 39 渲染邊界 | 12/12 | 三條路徑各 1、4、16、64 個 pass。RGBA8 checksum 均為 931548613。關閉讀回後各一個 submit |
| 46、63、78 subgroup 對照 | 20/20 | shuffle、ballot、reduction 及其對照，該裝置回報 subgroup 寬度 8 |

啟用 `--require-all` 後，缺少任何一條路徑都會失敗。若只跑已支援的路徑，請移除該選項並記錄跳過的項目。

## Mesa 26.2.2 單案執行時間

**首輪 697 個成功執行的測項中，26 案超過 5 秒（3.73%），全在 P6。** 最久的是 `89-524288tris`，耗時 **10.61 秒**。P0–P5 最久為 2.90 秒。維持原有 707 組固定設定及 P6 負載。

| 階段 | 成功／固定 | 跳過 | 超過 5 秒 | 最久的測項 | 秒 |
|---|---:|---:|---:|---|---:|
| P0 | 95/95 | 0 | 0 | `08-chase-16384k` | 1.89 |
| P1 | 196/196 | 0 | 0 | `27-4096-nearest` | 2.90 |
| P2 | 76/82 | 6 | 0 | `30-balanced-128` | 0.58 |
| P3 | 90/90 | 0 | 0 | `41-vs-independent` | 0.35 |
| P4 | 103/107 | 4 | 0 | `57-ps-serial` | 2.06 |
| P5 | 106/106 | 0 | 0 | `73-uniform-serial` | 1.60 |
| P6 | 31/31 | 0 | 26 | `89-524288tris` | 10.61 |
| **合計** | **697/707** | **10** | **26** | `89-524288tris` | **10.61** |

首輪失敗 0 案。P2 的 6 案缺少所需的佇列配置，P4 的 4 案缺少 ETC2 或 ASTC LDR 支援。這 10 案回傳 77，排除於耗時統計之外。

### 量測方式與適用範圍

- **版本與環境**　2026-12-24（UTC），[`830e582`](https://github.com/cclwylin/vk-microbench/commit/830e5826c7963c081ad0cea60c0997e4e323b42f)，CMake Release（`-O3 -DNDEBUG`）。Linux x86-64，Intel Xeon Platinum 8573C，容器 CPU 配額相當於兩個核心。Mesa 26.2.2-2 Lavapipe，LLVM 21.1.8，`LP_NUM_THREADS=2`。
- **執行方式**　依 P0–P6 runner 的 `--profile full` 順序逐案啟動獨立行程，每案跑一次，不含 `--boundaries`。關閉 Vulkan 驗證層，省略 `--verify`，沿用既有 Mesa 磁碟快取，未額外預熱。
- **計時範圍**　以 Python `time.monotonic_ns()` 量測啟動執行檔至行程結束並收完輸出的時間，包含 Vulkan 初始化、pipeline 建立、資料準備、等待工作完成、寫入 JSON 和清理。P6 也包含加速結構建置。計時不含列舉指令與事後檢查 JSON。
- **判讀**　以原始耗時 `> 5,000,000,000 ns` 分類，所有測項都跑到結束，未設 5 秒逾時。數據可用於估算這台主機的批次執行時間。實體 GPU 效能、C-model 執行時間與 simulator cycles 仍需在目標環境量測。

### 5 秒附近的重測

首輪耗時介於 4.5 至 5.5 秒的 **17 案**，按原順序各再跑兩次。這 17 案在三輪中分別有 **12、5、3 案**超過 5 秒。其中 12 案曾落在門檻兩側，以三次中位數判定則有 6 案超過 5 秒。只有這 17 案重測，上表保留完整首輪的統計。設定 CI 逾時時應預留主機負載與快取波動的空間。

<details>
<summary>P6 全部 31 案與 17 案重測明細（秒）</summary>

依首輪耗時由長到短排列。破折號表示該案未重測。

| 測項 | 首輪 | 首輪超過 5 秒 | 第二輪 | 第三輪 | 三次中位數 |
|---|---:|:---:|---:|---:|---:|
| `89-524288tris` | 10.609 | 是 | — | — | — |
| `90-coherent` | 7.360 | 是 | — | — | — |
| `89-131072tris` | 7.122 | 是 | — | — | — |
| `96-overlap` | 6.659 | 是 | — | — | — |
| `93-4096inst` | 6.111 | 是 | — | — | — |
| `90-jitter` | 6.075 | 是 | — | — | — |
| `89-8192tris` | 5.955 | 是 | — | — | — |
| `90-bounce` | 5.782 | 是 | — | — | — |
| `91-any-full` | 5.708 | 是 | — | — | — |
| `95-pipeline` | 5.668 | 是 | — | — | — |
| `91-closest-quarter` | 5.638 | 是 | — | — | — |
| `95-query` | 5.536 | 是 | — | — | — |
| `93-256inst` | 5.534 | 是 | — | — | — |
| `91-any-quarter` | 5.511 | 是 | — | — | — |
| `90-random` | 5.488 | 是 | 4.979 | 5.115 | 5.115 |
| `94-animated` | 5.480 | 是 | 4.136 | 4.231 | 4.231 |
| `92-alpha75` | 5.427 | 是 | 5.116 | 4.568 | 5.116 |
| `91-closest-full` | 5.413 | 是 | 4.635 | 4.997 | 4.997 |
| `89-512tris` | 5.409 | 是 | 5.169 | 4.625 | 5.169 |
| `92-alpha50` | 5.405 | 是 | 5.006 | 4.634 | 5.006 |
| `94-rebuild` | 5.358 | 是 | 5.162 | 5.576 | 5.358 |
| `92-alpha25` | 5.306 | 是 | 4.640 | 4.857 | 4.857 |
| `92-opaque` | 5.244 | 是 | 4.565 | 4.768 | 4.768 |
| `95-pipeline-anyhit` | 5.198 | 是 | 4.800 | 4.851 | 4.851 |
| `93-1inst` | 5.023 | 是 | 4.708 | 4.661 | 4.708 |
| `93-16inst` | 5.008 | 是 | 4.522 | 4.858 | 4.858 |
| `96-clustered` | 4.894 | 否 | 4.765 | 4.464 | 4.765 |
| `96-grid` | 4.729 | 否 | 5.169 | 5.533 | 5.169 |
| `94-build` | 4.714 | 否 | 4.028 | 4.906 | 4.714 |
| `94-update` | 4.685 | 否 | 4.722 | 4.510 | 4.685 |
| `96-longthin` | 4.664 | 否 | 4.663 | 4.462 | 4.663 |

</details>

## 接手修改時

| 工作 | 入口與注意事項 |
|---|---|
| 新增固定測項 | P0 清單在 `tools/p0.py`，P1–P6 清單在各自的 `pN.h`。同步更新 `tests/`、`tests/profiles.py`、README 和 plan。保留舊 case ID。 |
| 掃描 SIMT 與原子競爭 | `14-prefix-N` 的 N 從 0 到邏輯 wave 寬度，跨寬度時把寬度寫入 `--case-id`。邏輯寬度不會指定實體 subgroup。`19-ssbo-fan-N` 和 `19-shared-fan-N` 的 N 可取 1 到 64 的每個整數。 |
| 比較渲染路徑 | `p2_rendering.h` 處理傳統、核心與 KHR 入口。新增設定時同步維護 `p2.h`、`tools/presets.py` 和 `tests/rendering.py`。 |
| 調整擷取資訊 | `capture.h` 集中計數與記錄 feature。新增提交沿用 `capture::submit`，新增 feature 同步更新 `recordDevice`。索引與 runner 檢查在 `tools/captures.py`、`tools/presets.py`。 |
| 修改 shader | 執行 `./regen_shaders.sh` 後檢查各 header 和 `shaders.sha256`。本機 glslang 15.2.0 重建 P6 會有位元組差異，本次保留既有 P6 header。`--check` 核對已登記的檔案雜湊，沒有重編 GLSL。 |
| 修改 P6 | 先看 `p6_rt.h` 和 `tests/p6_cases.py`。92／95 要保留同一平移量以避開三角形共邊。94 更新 BLAS 後還要更新 TLAS。`94-animated` 在一個 workload submit 中做八輪更新和追蹤，每輪都要驗證。 |

優先在支援相關功能的裝置重跑 P2 的 33、37 與 P4 的 72。接著用 simulator 比較相同 pass 數的三種渲染路徑。固定 UV 梯度的各向異性過濾仍是[後續項目](plan.md#後續可做的圖形對照)。
