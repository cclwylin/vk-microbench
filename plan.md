# vk-microbench GPU simulator 測試計畫

先用 **4 個 frame、兩種 CS 順序、各一組 serial 對照**，回答「上一幀的 PS 還在執行時，下一幀的 VS 或 CS 能不能開始工作？」接著測單一單元的延遲、吞吐量和飽和點，才有基準解釋重疊後為什麼加速或變慢。

本文是實驗設計，沒有填入預估成績。時間一律用 simulator 的 cycle。VS 是 vertex shader，PS 是 Vulkan fragment shader，CS 是 compute shader。下列 counter 名稱描述需要的事件，可對應到不同 simulator 的實際欄位。

## 總數與原有測項

**P0～P6 共 96 個測試主題、707 組固定設定，均已實作。** P0 有 95 組、P1 有 196 組、P2 有 82 組、[P3](#p3-找出跨幀重疊的限制與瓶頸) 有 90 組、[P4](#p4-穩態吞吐跨幀相依與硬體利用率) 有 107 組、[P5](#p5-跨幀延遲與資料重用) 有 106 組、[P6](#p6-ray-tracing) 有 31 組。這是七份 runner 預設清單的總數，可執行的組數取決於裝置能力。

**原始測試與跨幀對照**共 23 組，含原本 19 組與 4 組跨幀對照。預設 `--test all` 仍只跑原本的 19 組。跨幀的九格是每對 frame 的觀察值，毋須為每格另跑一次。

| 測項 | 設定 | 組數 | 對應主題 ID |
|---|---|---:|---|
| Triangle | list / strip × 1、2、4、8、16 px | 10 | 21 |
| Pixel | RGBA8、RGBA16F、4× MSAA、depth、blend | 5 | 10、25、26 |
| Texel | 1024² nearest / linear，加上 256²、4096² linear | 4 | 27、28 |
| Overlap | CS before / after × trace / serial | 4 | 01，延伸至 02、32 |

### 依硬體問題選測項

| 階段 | 主題 | 先看哪個問題 | 建議對照 |
|---|---|---|---|
| P0 | 01–10 | 前端提交、VS／PS／CS、算術與記憶體基準 | 01 同一 CS 順序的 trace 與 serial、06 相依鏈、08 chase、09 copy |
| P1 | 11–29 | SIMT 分支、LDS、原子單元、光柵與取樣 | 14 分支遮罩、18 shared stride、19 同址競爭、25 深度、29 mip |
| P2 | 30–40 | 佇列、同步、資源相依與 tile 儲存 | 32 producer／consumer、33 跨佇列、39 load／store |
| P3 | 41–56 | 在途工作、subgroup、快取與 render pass 邊界 | 46 shuffle、50–51 位址、54 subpass、55 MSAA、56 stencil |
| P4 | 57–72 | 穩態排程、跨幀依賴、lane 利用率與記憶體寫入 | 57 連續 32 幀、58 event／barrier、60 提交切分、63 ballot、64 atomic |
| P5 | 73–88 | 跨幀延遲、資料重用、reduction、頂點讀取與 sample mask | 74 history、78 reduction、85 instance、87 MSAA 寫入 |
| P6 | 89–96 | BVH 遍歷、加速結構建置與光線管線 | 92 alpha、94 更新、95 query／pipeline、96 場景布局 |

**執行順序**　先用 `--profile smoke --run --verify --strict-validation --timeout 90` 做功能檢查。七份 runner 合計選 17 案，其中 P0 的記憶體預設縮到 4 KiB。驗證層須另行啟用。擷取時移除 `--verify` 並關閉驗證層，每批使用獨立目錄。`--profile trace` 每題取第一案，共 96 案。`--profile full` 保留 707 案的預設矩陣。要看成對的 trace／serial，請用 `python3 tools/p0.py --profile full --id 1` 列出四案。

**跨批次比對**　simulator 的 `run_id` 沿用 JSON 的 `case_id`。工作範圍為 `[workload_submit, workload_submit + workload_submits)`，`submit_count` 另計整個行程含上傳和驗證讀回的提交總數。先檢查裝置 UUID、驅動、啟用功能、SPIR-V 指紋與工作參數，再解讀 cycle 差異。用 `python3 tools/captures.py new --baseline old --overlap new.csv --baseline-overlap old.csv > diff.csv` 逐案比對。兩份 CSV 均由 `tools/overlap_cycles.py` 產生。圖像與 CS checksum 只做功能檢查，跨驅動的浮點結果可能不同。

### CI 與 C-model 單案執行

同一支程式可直接切換負載。以下指令都不計時，適合先驗證離屏渲染、單一 shader 階段及緩衝區讀回。

```sh
unset DISPLAY WAYLAND_DISPLAY WAYLAND_SOCKET
bin=./build/vk-microbench
"$bin" --profile smoke --test pixel --verify --json pixel.json
"$bin" --profile smoke --test stage --op vs --vertices 96 --iterations 4
"$bin" --profile smoke --test stage --op ps --width 64 --height 16
"$bin" --profile smoke --test stage --op cs --groups 2 --local-size 32 --verify
"$bin" --profile smoke --test memory --op chase --kib 4 --steps 32 --verify
"$bin" --profile smoke --test overlap --frames 3 --iterations 2 --verify
"$bin" --profile full --test pixel --no-sweep --fixed-passes 1
```

執行檔的 `smoke` 提供小型預設值，明確指定的參數優先，順序不影響負載。VS 可取原有 64×64 網格的前 3 至 24576 個頂點，須為 3 的倍數。PS 可獨立調整 render target。對照 CS 時，用 `groups_x × local_size` 核對 invocations。完整大小的圖形負載須保留 `--fixed-passes` 才能略過校準與計時。

Python runner 的 profile 用於挑選案例。P1–P6 維持固定尺寸。單案可用 `python3 tools/p0.py --case 05-cs-32 --run --verify --timeout 90 --out cs-check`。選用掃描可用 `python3 tools/p2.py --boundaries --case 39-dynamic-khr-16`。精確選案使用預設 full，不與 `--id` 並用。`--case-id` 只負責標記輸出。

### 39 傳統 render pass 與 dynamic rendering

每組固定一個 submit、256×256 RGBA8、單一 sample、同一組 VS／PS，並把 64 次 draw 分配到 1、4、16 或 64 個 pass。每次 draw 以 scissor 寫入相鄰的 4 欄，不重複覆蓋。第一個 pass 清除，其餘讀入前一個 pass 的結果，每個 pass 都 STORE，兩個 pass 間各有一次 color attachment barrier。三條路徑都只做一次初始 layout transition、pipeline 綁定、viewport 和 push constants 設定。

| 路徑 | 範例 | 檢查重點 |
|---|---|---|
| 傳統 render pass | `39-renderpass-16` | 使用相容的 CLEAR／LOAD render pass 和 framebuffer |
| Vulkan 1.3 核心 | `39-dynamic-16` | 啟用 `dynamicRendering`，呼叫核心入口 |
| KHR 擴充 | `39-dynamic-khr-16` | Vulkan 1.2 以上，明確啟用 `VK_KHR_dynamic_rendering` 並呼叫 KHR 入口 |

```sh
python3 tools/p2.py --boundaries --id 39 --run --verify --require-all --out rendering-checks
python3 tools/captures.py rendering-checks > rendering.csv
```

- 先確認 12 案的 `image_checksum`、`spirv_hashes` 和覆蓋像素一致。功能不支援時回傳 77，不會退回其他路徑。
- 擷取時省略 `--verify`。固定 N，比較 `39-dynamic-khr-N` 和 `39-renderpass-N` 的工作批次 cycle 差，再與核心入口交叉核對。兩個 dynamic 入口可能落到同一套實作。
- 另看前端停頓、batch 切分、tile load／store bytes 與 barrier 等待。跨 N 的差異包含資料保留與同步成本，不能全部歸因於 begin／end 指令。GPU trace 無法單獨推算 CPU 建立物件的開銷。

### 後續可做的圖形對照

現有 texel 可設定 `--aniso`。若要比較實際 tap 數，下一步是加入固定 UV 梯度比的變體，逐級掃描上限並核對 sampler counter。只改上限無法保證取樣器增加 tap 數。

### P0 執行入口

P0 的 10 個主題都有固定工作量模式。預設矩陣共 **95 組**，包含上述 4 組跨幀對照，與原有設定有重疊，不將兩份清單直接相加。

| ID | 01 | 02 | 03 | 04 | 05 | 06 | 07 | 08 | 09 | 10 |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 組數 | 4 | 8 | 15 | 6 | 9 | 12 | 7 | 13 | 9 | 12 |

```sh
python3 tools/p0.py
python3 tools/p0.py --run --out captures
python3 tools/p0.py --id 8 --id 9 --max-kib 1024 --run --verify --out checks
```

第一條只列出命令，第二條逐組執行，第三條示範縮小工作集並回讀計算結果。腳本預設使用 `./build/vk-microbench`，可用 `--bin` 指定其他路徑。JSON 記錄工作量，trace 仍需用擷取工具錄製。見 [README](README.md#fixed-workloads-for-simulator-captures)。

### P1 執行入口

P1 的 19 個主題共 **196 組**固定設定，含 75 組 compute 和 121 組 graphics。P0 和 P1 兩份預設清單合計 291 組。原始 19 組 rate 測試仍保留獨立入口。

| ID | 11 | 12 | 13 | 14 | 15 | 16 | 17 | 18 | 19 | 20 |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 組數 | 4 | 8 | 9 | 4 | 15 | 3 | 9 | 8 | 7 | 8 |

| ID | 21 | 22 | 23 | 24 | 25 | 26 | 27 | 28 | 29 |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 組數 | 15 | 20 | 6 | 12 | 18 | 24 | 6 | 2 | 18 |

```sh
./build/vk-microbench --list-p1
./build/vk-microbench --test p1 --op 28-dependent --json dependent.json
python3 tools/p1.py --id 14 --id 19 --wave-size 32 --run --out p1-traces
python3 tools/p1.py --run --verify --require-all --out p1-checks
```

- 錄製時省略 `--verify`，用 JSON 中從 0 起算的 `workload_submit` 定位工作。P1 不做校正或計時。效能與 counter 由 simulator 取得。
- 功能檢查時加 `--verify`，在工作完成後回讀，與 CPU 計算值、像素覆蓋或取樣結果比對。每次使用新的輸出目錄。`11-fp16` 需要 Vulkan 1.2 的 `shaderFloat16`，不支援時跳過，加上 `--require-all` 會將跳過視為失敗。
- 第 14、19 項的 `--wave-size` 預設為 32，只控制邏輯分組。第 16 項用 8 MiB 工作集製造 cache 壓力，是否驅逐要看 counter。第 17 項以 4 KiB page、64 B cache line 計算位址。第 19 項的跨 workgroup 共用位址只適用於 SSBO。

### P1 額外邊界掃描

- **14 分支比例**　`--test p1 --op 14-prefix-7 --wave-size 32` 讓每組前 7 個 lane 走第一條路徑。對每個寬度 W，從 0、1、W/2、W−1、W 開始看 active lane、branch 與發射週期。N 可取 0 到 W，五種寬度共 129 組參數。邏輯分組無法指定實體 subgroup 寬度，請搭配 ISA 檢查編譯器是否改用 predication。
- **18 Shared memory**　`18-strideN` 逐一掃描 0 到 33 個 32-bit word。每個 workgroup 有 64 個 lane，每個 lane 從 `lane × N` 開始連讀 32 個 word，共用 8448 bytes。0 可觀察同址廣播，15／16／17 和 31／32／33 可觀察對齊與錯開時的差異。依 simulator 的 bank 數、bank 寬度、實際發射群組與 replay counter 判斷衝突。
- **19 原子競爭**　`19-ssbo-fan-N` 和 `19-shared-fan-N` 讓相鄰 N 個 lane 共用計數器，逐一掃 1 到 64，共 128 組。每組維持 131072 次 atomic add。SSBO 按整個 dispatch 的 4096 個 lane 分組，shared 在每 64 個 lane 重新分組。N=7 時 shared 每組有 9 個滿載計數器和 1 個單 lane 計數器，核對 `full_counters_per_scope` 與 `tail_lanes` 可以辨識尾組效應。
- **46／63／78 Subgroup**　46 比較 31 輪 XOR shuffle 與 shared 交換。63 比較 ballot 壓縮和逐 lane 原子操作。78 比較 subgroup 部分和與兩種 shared reduction tree。讀取 `subgroup_size` 核對裝置寬度。63 和 78 還包含壓縮或歸約收尾，不能把總 cycle 當成單一 subgroup 指令延遲。

```sh
python3 tools/p1.py --boundaries --id 14 --wave-size 32 --run --verify --out masks-w32
python3 tools/p1.py --boundaries --id 18 --id 19 --run --verify --out memory-checks
python3 tools/p3.py --id 46
python3 tools/p4.py --id 63
python3 tools/p5.py --id 78
```

`--boundaries` 搭配預設的 full profile。不同 wave 寬度請分目錄，避免重用同名 manifest。P1 全部寬度的 129 組分支、34 組 stride 和 128 組 fan-in 共 291 組，其中 8 個 stride 名稱也在固定清單。P2 另有 12 組渲染對照。相較於先前可用參數，本次增加 26 個 stride、114 個 fan-in 和 12 個渲染設定，共 152 組。原有 707 案維持不變。

### P2 執行入口

P2 的 11 個主題共 **82 組**，包含排程與同步 48 組、tile 與壓縮 34 組。

| ID | 30 | 31 | 32 | 33 | 34 | 35 | 36 | 37 | 38 | 39 | 40 |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 組數 | 9 | 12 | 6 | 6 | 4 | 4 | 3 | 4 | 18 | 13 | 3 |

```sh
./build/vk-microbench --list-p2
./build/vk-microbench --test p2 --op 30-ps-128 --json ps-heavy.json
python3 tools/p2.py --id 31 --id 32 --run --out p2-traces
python3 tools/p2.py --run --verify --out p2-checks
```

- 第 30 項每組 4 幀，每幀一個 submit。第 31 項 A 是 CS，B 是繪圖。`same` 放在同一個 submit，`cross` 將兩份工作分別放在相鄰的兩個 submit。第 34 項固定 8 幀，重用前只等該組資源的 fence。
- 第 32 項只有 `read-vs` 與 `read-ps` 讀取 CS 寫入的資料。功能驗證時比較每個輸出值，另記錄 `color_checksum`。四種獨立工作應得到相同結果。
- 第 33、37 項的第一個 submit 執行 CS 或 copy，第二個 submit 繪圖。相依組用 binary semaphore 等待資料供 PS 讀取。裝置只有一條通用 queue 時，雙 queue、專用 compute、專用 transfer 各跳過兩組，仍可執行 76 組。加上 `--require-all` 可要求全部支援。
- 第 38 項以 16、32、64 px 為假設邊界，三角形兩直角邊各掃邊界前後 1 px。第 39 項的 LOAD 有獨立初始化，4× MSAA 的 DONT_CARE 只丟棄多重取樣影像，resolve 保留。第 40 項固定 256² RGBA8，觀察壓縮時另記 PS 工作量。
- `workload_submit` 是從 0 起算的第一筆工作提交，順序依 host 呼叫計算。`workload_submits` 是要分析的提交數量。錄製時省略 `--verify`。Mesa 可用於驗證輸出與同步，效能數據取自 simulator。

### P3 執行入口

P3 的 16 個主題涵蓋跨幀資料相依、共享資源競爭、記憶體並行度與圖形管線。建議先錄製第 41、42、43、49 項的 27 組設定。

```sh
./build/vk-microbench --list-p3
./build/vk-microbench --test p3 --op 41-ps-precise --json ps-dependency.json
python3 tools/p3.py --id 41 --id 42 --id 43 --id 49 --run --out p3-first
python3 tools/p3.py --run --verify --require-all --out p3-checks
```

- 第 41 項先做 4 次初始化，再送 4 幀工作。JSON 的 `workload_submit` 從 0 起算，`workload_submits` 是工作提交數。每幀先 draw 再 dispatch。以 `41-ps-independent`、`41-ps-execution`、`41-ps-precise`、`41-ps-all` 對照，換成 `vs` 可測 VS 消費資料的情形。
- 第 46 項採用 Vulkan 1.3 的完整 subgroup 與裝置實際寬度。第 48 項需要 Vulkan 1.2 的 SSBO 非一致索引。第 55、56 項需要對應的 MSAA、sample shading 或 S8 stencil 支援。缺少支援時回傳 77，runner 會列為跳過。加 `--require-all` 可要求零跳過。
- 第 50、51 項預設採假設映射，64 B cache line、64 個 set、8 個 bank、每 bank 的 row 長 8 KiB。實驗前應核對 simulator 位址映射。可用 `--offsets FILE` 指定單組位址，或用 `tools/p3.py --offsets-dir DIR` 逐組載入。格式見 [README](README.md#p3-address-maps)。
- `--verify` 只用於功能檢查，Mesa 不收集效能。錄製時省略 `--verify`，使用外部工具擷取，再由 simulator 統計 cycle 和事件。

### P4 執行入口

第 57～72 項共 107 組。執行第 57 項可擷取 32 幀的 VS、PS、CS。第 58 項改變跨幀相依距離。建議先錄製第 57、58、61、68 項共 32 組。

```sh
./build/vk-microbench --list-p4
./build/vk-microbench --test p4 --op 58-ps-d2-event --json ps-d2.json
python3 tools/p4.py --id 57 --id 58 --id 61 --id 68 --run --out p4-first
python3 tools/p4.py --run --verify --out p4-checks
```

- 擷取時省略 `--verify`。每組只送一次固定批次，不校正、不查時間。從 JSON 的 `workload_submit` 起算，取 `workload_submits` 次提交。功能驗證會在工作結束後另外回讀。
- 第 57～60 項的 `command_map` 記錄每個 draw、dispatch 的邏輯幀、提交和命令位置。第 59 項另記 `strip`。第 60 項可在一次提交內含多幀，需依對應表還原。分析方式見[第 4 節](#4-counter-與結果格式)。
- 第 62 項和第 63 項的 ballot 組需要 Vulkan 1.1 compute subgroup。第 65 項 texel 組要能讀 RGBA32_UINT，第 69 項要能上傳 D32，第 72 項依格式檢查取樣和過濾支援。缺少功能時回傳 77，runner 標示跳過原因。加 `--require-all` 可要求全部支援。

### P5 執行入口

第 73～88 項共 106 組。先錄第 73、74 項，檢查單幀突發負載和跨幀歷史資料的影響，再用第 77、84 項查同一個 wave 內的工作差異與 cache 填入範圍。

```sh
./build/vk-microbench --list-p5
./build/vk-microbench --test p5 --op 74-ps-image-history --json feedback.json
python3 tools/p5.py --id 73 --id 74 --id 77 --id 84 --run --out p5-first
python3 tools/p5.py --id 75 --id 76 --run --out p5-traces
python3 tools/p5.py --run --verify --require-all --out p5-checks
```

- 每組只執行一批工作。擷取時省略 `--verify`，以 JSON 的 `workload_submit` 和 `workload_submits` 取出工作區間。第 74 項的 32 次上傳、第 87 項回讀四個 sample 的驗證 pass 都在區間外。
- 第 74 項名稱依序標示讀歷史資料的 stage、CS 的影像來源、下一幀的歷史來源。例如 `74-ps-image-history` 兩段都讀實際輸出，`74-ps-copy-history` 只有 CS 讀預填影像，`74-ps-copy-copy` 兩段都讀副本。
- 第 78 項的 subgroup 組需 Vulkan 1.1 compute subgroup 的 BASIC 和 ARITHMETIC，另兩種 shared 路徑可獨立執行。第 87 項需可取樣的 4× RGBA8 color attachment。不支援時程式回傳 77，runner 會列出原因。省略 `--require-all` 可允許跳過。

### P6 執行入口

第 89～96 項共 31 組，是 ray tracing 專項。先錄第 89、90 項，確認 traversal 隨場景規模和 ray coherence 的變化，再用第 94 項看 AS build/update 成本。

```sh
./build/vk-microbench --list-p6
./build/vk-microbench --test p6 --op 90-random --json random.json
python3 tools/p6.py --id 89 --id 90 --run --out p6-first
python3 tools/p6.py --run --verify --require-all --out p6-checks
```

- 每輪追蹤 256×256 條 ray，由一次 dispatch 或第 95 項的 traceRays 執行。只有 `94-animated` 跑八輪。擷取時省略 `--verify`，依 JSON 的 `workload_submit` 取出唯一一筆工作提交，排除上傳、前置建置及回讀。
- `--verify` 會在工作結束後回讀，逐輪比對 CPU 參考命中數 `expected_hits`。alpha 組另查每條射線的命中判定，避免正負誤差互相抵消。更新組另核對每輪命中距離。
- P6 需 Vulkan 1.2 加 `VK_KHR_acceleration_structure`、`VK_KHR_ray_query`；第 95 項 pipeline 組另需 `VK_KHR_ray_tracing_pipeline`。不支援時程式回傳 77，runner 會列出原因。省略 `--require-all` 可允許跳過。
- Mesa 26.2.2 Lavapipe 用於功能與同步驗證。到實體 RT 硬體或 simulator 時，先核對命中結果與驗證訊息，再用 simulator 的事件分析效能。

## 1. 先跑這四筆

在含有 `--test overlap` 的版本建置後執行。每條命令各錄一份完整 trace。若用 CMake，將執行檔路徑改成 `./build/vk-microbench`。

```sh
./vk-microbench --test overlap --frames 4 --iterations 32 --cs-order after  --overlap-mode trace  --json after.json
./vk-microbench --test overlap --frames 4 --iterations 32 --cs-order after  --overlap-mode serial --json after-serial.json
./vk-microbench --test overlap --frames 4 --iterations 32 --cs-order before --overlap-mode trace  --json before.json
./vk-microbench --test overlap --frames 4 --iterations 32 --cs-order before --overlap-mode serial --json before-serial.json
```

| 命令順序 | 每幀提交的工作 | 優先觀察的跨幀組合 |
|---|---|---|
| after | Draw → Dispatch | CS(N) × VS(N+1)、PS(N) × VS(N+1) |
| before | Dispatch → Draw | PS(N) × CS(N+1)、PS(N) × VS(N+1) |

- 每個 frame 對應一次 `vkQueueSubmit`，從 0 編號，只有一條 graphics + compute queue。沒有 present。擷取工具若用 present 切幀，請改以 submit 或整段程式為邊界。
- 每幀使用獨立的 color target 與 CS output。一次 draw 畫 8,192 個三角形，24,576 個頂點，覆蓋 256×256 RGBA8。一次 dispatch 有 1,024 組，每組 64 個 invocation。提交順序不保證硬體執行順序。
- `trace` 在四幀之間沒有顯式相依性。`serial` 在每個 frame 開頭（第一幀除外）插入 ALL_COMMANDS → ALL_COMMANDS execution barrier。兩者都只在整批結束後等待一次。
- 這兩個模式都只送一批工作，不做校正、讀取 shader clock、寫入計時用 atomic 或插入 query。`--json` 是工作量設定，實際週期和 overlap 取自 simulator。另有 `clock` 模式可選用 shader 取樣，與這四份 trace 分開分析。
- 建議先保留中間的 1→2 這對，再看 0→1 和 2→3，分開觀察啟動和排空。若資源有限，先用 2 幀、8 iterations 確認 trace，再加長工作。可選範圍為 2–8 幀、1–4096 iterations。

### 1.1 先定義「有重疊」

對每個 `frame_id × stage`，把所有核心在同一時脈域發出該階段指令的 cycle 取聯集。VS 與 PS 必須從 shader stage 標籤分辨，不能只用 draw 的開始和結束時間。將每對相鄰幀各輸出一張 3×3 矩陣，列是 N，欄是 N+1。

| N ＼ N+1 | VS | PS | CS |
|---|---|---|---|
| VS | VS × VS | VS × PS | VS × CS |
| PS | PS × VS | PS × PS | PS × CS |
| CS | CS × VS | CS × PS | CS × CS |

令 A、B 為某一格的兩個 cycle 集合。

- **同時發射**以 `|A ∩ B| > 0` 判定。記錄交集週期數、`100 × |A ∩ B| / min(|A|, |B|)` 和非零 frame pair 數。分母為 0 要標 N/A。九格可能重複計到同一週期，不能相加當整體重疊率。
- **同時駐留**另算兩個 stage 都有 resident wave 的週期。若只能取得 in-flight 區間，就標示為在途重疊。wave 等資料、被搶占時也可能在途。若只拿得到整個 draw 的起訖，就無法判定 VS × PS。
- **同核心或不同核心**先算全晶片，另算各核心內的交集再取聯集。只有前者非零，代表並行發生在不同核心。單發射核心可以交錯執行兩個 wave，仍然沒有同週期雙發射。
- **實際效益**用相同 CS 順序、相同工作量的 `serial batch cycles / trace batch cycles`。再看穩態相鄰 frame 完成間距和個別 frame latency。若完成會亂序，另外報告每批完成幀數除以批次週期。
- **對照條件**為 serial 九格皆零且每幀工作量一致。若 serial 有交集，優先查 frame 標籤、時脈換算、barrier 模型與擷取邊界。先排除資料問題，再解讀 trace。若 trace 全零，只能說這組工作下沒有觀察到同時發射。

例如 PS(1) 在 `[10,20)` 和 `[30,40)` 發射，VS(2) 在 `[15,35)` 發射，交集共 10 cycles，比例為 50%。中間空檔不計入。

## 2. 測項清單與實作順序

**現有**表示已有對應 workload。各項 counter 仍需由 simulator 提供。每列先取最小值、中間值和最大值，只有出現轉折才加密取樣，避免跑完整笛卡兒積。

### P0　先建立可解釋的基線

| ID | 狀態 | 測法與參數 | 要看的數據 |
|---|---|---|---|
| 01 | 現有 | 前述四筆跨幀測試，固定 4 幀、32 iterations | 九格 overlap、batch cycles、frame latency |
| 02 | 現有 | 固定每幀工作量，掃 2 / 4 / 8 幀；另固定 4 幀掃 8 / 32 / 128 iterations | 完成間距、在途幀數峰值、從何處開始飽和 |
| 03 | 現有 | 空 command buffer、零工作量 draw / dispatch、最小非零工作量各做 1 / 16 / 256 次 | command processor cycles、實際解碼命令數。確認空命令是否被 driver 消掉 |
| 04 | 現有 | 同一 payload 拆成 1 / 4 / 16 次 draw 或 dispatch，總頂點或 thread 數固定 | cycles 對命令數的斜率、前端空轉、啟動成本 |
| 05 | 現有 | 分別讓 VS、PS、CS 跑重算術，另外兩階段降到最小。VS 可用 rasterizer discard，須保留可觀測輸出 | 各 stage 的 issued instructions/cycle、有效 lane/cycle、工作量與 cycles 的斜率 |
| 06 | 現有 | FP32 FMA 單相依鏈，掃 16 / 64 / 256 次。再改 2 / 4 / 8 條獨立鏈，保持總指令數 | 每步相依延遲、最大 FMA/cycle、scoreboard stall、暫存器數 |
| 07 | 現有 | CS 固定總 invocation，local size 32 / 64 / 128 / 256，另掃 group 總數 | resident / eligible waves、occupancy、尾端未滿 wave、每核心分配 |
| 08 | 現有 | SSBO 隨機置換的 pointer chase，單 lane、單鏈，工作集從 4 KiB 倍增至超過 L2 | cycles/load、L1/L2 hit、miss latency、TLB miss，找容量轉折 |
| 09 | 現有 | SSBO 連續 read、write、copy 分開，固定可驗證輸出，掃 1 / 4 / 16 個獨立 request | 有效 bytes/cycle、L2 與 DRAM 實際 bytes/cycle、未完成請求數 |
| 10 | 現有 | 固定 256² RGBA8，掃 1 / 4 / 16 層，另對照開 depth、blend、MSAA 4× | covered pixels、PS invocations、samples written、color/depth traffic |

### P1　解釋單元瓶頸與共享資源競爭

| ID | 狀態 | 測法與參數 | 要看的數據 |
|---|---|---|---|
| 11 | 現有 | 同一份 GLSL 比較 FP16 / FP32 / INT32 與 FP+INT 混合，檢查實際 ISA | 指令吞吐、雙發射、型別轉換、硬體是否真的使用 FP16 |
| 12 | 現有 | reciprocal、rsqrt、sin、exp2 分別跑單鏈與獨立鏈 | 特殊函數單元 busy、每次展開後的指令數、相依延遲 |
| 13 | 現有 | 保持運算量，調整同時存活的值與每組 shared memory | registers/thread、spill bytes、active waves、資源限制點 |
| 14 | 現有 | 等量分支工作，對照全 wave 同向、連續半數、奇偶 lane、固定亂數 | active lane 比例、分支重聚成本、每次有效輸出指令數 |
| 15 | 現有 | 固定讀取量，掃 4 / 8 / 16 / 64 / 128 B stride 與 0 / 4 / 16 B 偏移 | requests、sectors/request、有效 bytes ÷ 搬移 bytes |
| 16 | 現有 | 相同運算量下，重複使用同一工作集、循環多個工作集、以大 buffer 驅逐 | 冷熱 cache 差、eviction、writeback、L2 共用干擾 |
| 17 | 現有 | 固定 cache line 數，改每頁使用行數和 page stride，逐步增加頁數 | TLB hit / miss、page walk cycles。未建模頁表時跳過 |
| 18 | 現有 | workgroup shared memory 做 broadcast、連續、2ⁿ stride 與加一欄 padding | bank conflict、replay、每組完成時間 |
| 19 | 現有 | atomicAdd 到每 lane、每 wave、每組或全域共用位址。對照 shared 與 SSBO | atomics/cycle、重試、序列化時間、最終總和 |
| 20 | 現有 | 固定總算術量，掃每 workgroup 0 / 1 / 4 / 16 次 barrier，加入不等長工作 | barrier wait cycles、先到者空等、可發射 wave 數 |
| 21 | 現有 | 相同三角形數，掃 list / strip、1 / 2 / 4 / 8 / 16 px，另加 indexed list | VS 工作量、post-transform cache 命中、setup triangles/cycle、實際覆蓋 |
| 22 | 現有 | 保持頂點數，掃 vertex stride、attribute 數、AoS / SoA、索引重用距離 | vertex fetch bytes、cache miss、VS 啟動間距 |
| 23 | 現有 | 分別製造背面、完全在視錐外、跨 clipping plane、退化及 subpixel 三角形 | 輸入、裁剪後、剔除、產生 fragment 的 primitive 數 |
| 24 | 現有 | 固定投影面積，改細長比、邊界相位與覆蓋密度 | quad 利用率、helper invocations、shaded / covered 比例 |
| 25 | 現有 | 重疊圖層按近到遠、遠到近排序，掃 0 / 50 / 100% 遮擋，另測 discard 與寫 gl_FragDepth | early / late Z reject、PS 次數、depth bytes |
| 26 | 現有 | RGBA8 / RGBA16F、blend、MSAA 1× / 4×，另加 1 / 2 / 4 個 MRT | color sample writes、讀改寫、resolve cycles、實際外存流量 |
| 27 | 現有 | texture 256² / 1024² / 4096²，nearest / linear，固定畫面與 samples/pixel | texture requests/cycle、filter taps、cache hits、紋理資料流量 |
| 28 | 現有 | 對照固定步進取樣與用上一次取樣結果決定下一個座標的真相依鏈 | cycles/sample、未完成 texture requests、sampler stall |
| 29 | 現有 | 同一紋理比較相鄰、跨行、固定亂數 UV，再掃 mip level 與 trilinear | cache line 重用、taps/request、LOD 切換成本 |

### P2　排程、同步與架構專項

| ID | 狀態 | 測法與參數 | 要看的數據 |
|---|---|---|---|
| 30 | 現有 | 把各 stage 的 iterations 獨立調成 8 / 32 / 128，做 VS-heavy、PS-heavy、CS-heavy 和平衡幀 | 哪個階段拖長 frame、哪一格 overlap 改變 |
| 31 | 現有 | 固定總工作，對照 A→B 與 B→A、同幀與跨幀。分別搭配 ALU+ALU、ALU+memory、texture+memory | 同時發射、完成時間、共享頻寬、每個 stage 的變慢幅度 |
| 32 | 現有 | 獨立資源下比較無 barrier、指定 stage execution barrier、ALL_COMMANDS。另做 CS 寫入供 VS 或 PS 讀取的正確 memory barrier | flush / invalidate、等待週期、資料 checksum、被阻塞的 stage |
| 33 | 現有 | 比較單 queue、同 family 雙 queue、專用 compute queue。獨立工作與 semaphore 相依分開 | queue busy、交集、等待區間、是否映射到相同引擎 |
| 34 | 現有 | 固定 8 幀，改用 1 / 2 / 3 / 4 組循環資源。重用前等待該資源的完成訊號 | 資源重用等待、在途數、吞吐與延遲的折衷 |
| 35 | 現有 | 同樣的 draw，分別重複相同 pipeline、交替 pipeline、改 descriptor、只改 push constant | command bytes、state change、前端與 shader 空轉 |
| 36 | 現有 | 大 dispatch 與小 draw 混跑，再把 dispatch 切成 4 / 16 份 | 小工作的排隊時間、最大等待、搶占或排程粒度 |
| 37 | 現有 | 複製與繪圖使用獨立 buffer，對照單 queue 及可用的 transfer queue，再加 copy→consumer 相依 | copy engine busy、memory contention、consumer 等待 |
| 38 | 現有 | 若有 tile 模型，掃 tile 邊界前後一個 pixel、不同三角形覆蓋的 tile 數、幾何集中與平均分布 | tile 數、每 tile primitive 清單、binning cycles、負載不均 |
| 39 | 現有 | tile renderer 比較 attachment CLEAR / LOAD、STORE / DONT_CARE、單 pass / 拆 pass、transient MSAA resolve | tile load/store bytes、spill 次數、外存頻寬、resolve 成本 |
| 40 | 現有 | 若有壓縮模型，固定格式及覆蓋率，對照純色、漸層、固定亂數輸出 | 未壓縮大小與實際 bytes 比、metadata 流量、壓縮單元 busy |

### P3 找出跨幀重疊的限制與瓶頸

建議先跑 41、42、43、49 共 27 組。四項依序檢查工作能否提早開始、同時執行是否互相拖慢、最後少數 workgroup 是否拖長整幀，以及有多少記憶體延遲可被其他請求隱藏。這一輪只需一條支援 graphics 和 compute 的 queue。

| 範圍 | 主題 | 組數 |
|---|---|---:|
| 41–44 | 跨幀相依、資源競爭、排程與間接命令 | 25 |
| 45–48 | 指令擷取、跨 lane 通訊、插值與資源索引 | 24 |
| 49–52 | 記憶體並行度、cache 衝突與 DRAM | 22 |
| 53–56 | 圖片相依、pass 間資料傳遞、MSAA 與 stencil | 19 |
| 合計 | 16 個主題 | **90** |

#### 41–44　跨幀相依與排程

| ID | 組數 | 測法與對照 | 要看的數據 |
|---|---:|---|---|
| 41 | 8 | 固定 4 幀，每幀先 draw 再 dispatch。CS(N) 產生下一幀 VS 或 PS 會讀的 SSBO。兩種消費階段各做獨立、只等執行、精確資料相依、全階段資料相依四組 | CS(N) 最後寫入、下一幀 VS / PS 首次發射與首次讀取、九格 overlap、batch cycles |
| 42 | 7 | 固定繪圖負載為最小 VS 搭配 PS 串流讀，CS 分別做 ALU 與串流讀。跑繪圖單獨 1 組、CS 單獨 2 組，再各做 serial 和允許重疊的配對 4 組。兩邊使用互不相交的 buffer，配對時固定先 dispatch 再 draw，serial 在兩者間加 ALL_COMMANDS execution barrier | 各工作單獨與配對的完成時間、issue 交集、L2 miss、DRAM bytes/cycle、等待記憶體的週期 |
| 43 | 4 | 固定 256 個 workgroup，每組 64 lanes。均勻組每 lane 做 64 次更新。其餘三種設定中，32 個 workgroup 每 lane 做 288 次，另 224 個做 32 次。較重的工作排在 group ID 前段、尾段或每 8 組一個 | 各核心實際領取順序、第一組與最後一組完成時間差、剩下 10% workgroup 未完成時的閒置核心數 |
| 44 | 6 | 固定 64 次 draw 或 64 次 dispatch。各比較直接命令、預填 indirect buffer、CS 產生 indirect buffer。同一類別的三組採用相同參數與輸出範圍 | 命令讀取流量、前端等待、第一個 VS / CS 的發射週期、產生命令的 CS 成本 |

**第 41 項怎麼隔離 barrier 的影響**

1. 每幀有自己的輸出，frame 0 的輸入預先填好。獨立組與只等執行組讀另一份預填資料，內容等於前一幀的預期輸出。所有組都保留相同 CS 寫入和消費端讀取。只等執行組在下一幀的 draw 前加 CS → VS 或 CS → PS execution barrier。
2. 兩個有資料相依的組別讀前一幀真正寫入的 buffer。兩者都對同一範圍使用 `SHADER_WRITE → SHADER_READ`。精確組指定 CS → VS 或 CS → PS，寬範圍組改為 `ALL_COMMANDS → ALL_COMMANDS`。禁止用未同步讀寫當對照。
3. 四組逐幀比對相同的輸出。先看中間的 1→2 幀。若只有 PS 需要資料，檢查 VS 能否先發射。精確同步允許的並行程度仍取決於硬體與排程。

**第 42 項怎麼解讀**　以第一筆工作可執行到整批完成的週期算 `speedup = serial_cycles / paired_cycles`。各工作再用首次發射到完成的週期算 `slowdown = paired_span / solo_span`。若有 issue 交集、speedup 接近 1、兩邊 slowdown 都增加，對照 ALU 組及 DRAM 排隊事件再判斷是否為頻寬競爭。只能取得整個 draw 的時間時，標成 graphics，不能當成 PS 單獨的時間。

第 43 項三種不均勻分布的總更新量都與均勻組相同。workgroup ID 不保證執行順序，需記錄實際派發。第 44 項的 GPU 產生命令組必須用 `COMPUTE_SHADER / SHADER_WRITE → DRAW_INDIRECT / INDIRECT_COMMAND_READ` 同步，分開報告產生與消費命令的週期。

若第 41 項只有寬範圍同步壓低 overlap，優先縮小同步範圍。若第 42 項兩份串流工作同時變慢，先跑第 49 項，再依 memory counter 選 50～52。若只有最後少數核心仍忙，先跑第 43 項，核對工作分配。

#### 45–48　Shader 與資料傳遞

| ID | 組數 | 測法與對照 | 要看的數據 |
|---|---:|---|---|
| 45 | 4 | 同一條 256 步整數相依鏈，迴圈展開 1 / 4 / 16 / 64 步。保持輸入與有效更新次數一致，檢查編譯後 ISA 與結果 | 實際程式碼 bytes、I-cache miss、取指停頓、分支數、暫存器與 spill。若 ISA 相同就合併解讀 |
| 46 | 6 | CS 用 subgroup shuffle XOR 與 shared memory 加 barrier 實作相同的跨 lane 交換。各測 XOR mask 1 / 2 / subgroup 寬度的一半，固定交換輪數與輸出 | 每輪 cycles、shuffle 指令、shared replay、barrier wait。使用裝置實際 subgroup 寬度，僅測完整且寬度至少 8 的 subgroup |
| 47 | 9 | 固定幾何與覆蓋，輸出 1 / 4 / 8 個 vec4 varying，各測 flat、noperspective、smooth。頂點的 clip w 不同，保持投影位置相同，PS 消費所有分量 | VS 匯出量、插值器 busy、PS 輸入等待、每像素 cycles。各模式依自己的插值公式驗證 |
| 48 | 5 | 固定讀取次數，descriptor array 各項指向同一份唯讀資料。先測索引固定，再用 4 或 16 個索引，分別讓相鄰 lane 成群或交錯取用，每種索引出現次數相同 | 每個 subgroup 的不同索引數、descriptor cache miss、資源選擇序列化、資料 cache hit。核對 ISA 仍有動態索引 |

#### 49–52　從相依載入追到 DRAM

| ID | 組數 | 測法與對照 | 要看的數據 |
|---|---:|---|---|
| 49 | 8 | 延伸第 08 項。固定一個有效 lane，總工作集 64 KiB 或 8 MiB，各分為 1 / 2 / 4 / 8 條獨立的隨機 pointer chain，輪流前進。每組共做 32,760 次相依載入，另讀每條鏈的起點，回讀各鏈終點 | cycles/load、平均與峰值 outstanding misses、miss 追蹤表滿載週期、暫存器數。對照第 09 項串流頻寬 |
| 50 | 8 | 固定 32,759 次相依載入，循環讀 4 / 8 / 16 / 32 條 cache line，各做集中在同一 cache set 與分散到不同 set 的對照。用 simulator 位址映射選址 | 各 set 的 hit、替換與 eviction、每輪 miss 數。另核對 page 數、TLB miss，避免把轉譯成本算成衝突 |
| 51 | 3 | 固定 1,024 次非重複資料讀取與 16 組各 64 個 invocation，依 DRAM 映射建立同 bank 同 row 連讀、同 bank 不同 row 交替、分散多 bank 三種序列。核對到達控制器的實際順序 | row hit / conflict、ACT / PRE 次數、bank busy、排隊與服務週期、實際 DRAM bytes |
| 52 | 3 | 固定讀寫比例 1:1、總 bytes、分離的讀寫位址及連續存取順序。每 1 / 4 / 16 批請求切換讀寫方向，讀取結果另存 checksum | 控制器實際讀寫切換次數、write queue 深度、排空週期、匯流排利用率。核對 cache 合併與延後回寫 |

第 49 項每條鏈內的下一個位址取決於前一筆資料，各鏈間不共享節點。記錄實際 miss 比例，不能假設 8 MiB 必定超過 L2。第 50、51 項需能確認位址對應的 set、bank 或 row。若只有 Vulkan 虛擬位址，保留位址序列與實測事件，將無法確認的映射標成未知。第 52 項以控制器實際看到的切換為準，不能由 shader 指令順序直接推算。

#### 53–56　Render pass 與固定功能單元

| ID | 組數 | 測法與對照 | 要看的數據 |
|---|---:|---|---|
| 53 | 8 | CS storage image 寫入或 PS color attachment 寫入，下一個 draw 的 PS 讀同一張圖。各比較消費端 GENERAL / SHADER_READ_ONLY_OPTIMAL，以及精確 / ALL_COMMANDS 同步。兩種同步都保留正確寫入與讀取 access mask | 最後寫入至首次可讀的間隔、layout transition、flush / invalidate、外存流量、逐像素驗證 |
| 54 | 4 | 固定兩次全螢幕 draw，第二次只讀同座標像素。比較同一 render pass 的 input attachment 與拆 pass 後 texelFetch，分別用 RGBA8 / RGBA16F。兩路都保留中間圖的 STORE | 中間圖讀寫 bytes、tile reload、pass 切換成本。前者用 BY_REGION subpass dependency，後者用 image barrier |
| 55 | 3 | 固定 4× MSAA、全覆蓋與相同 resolve，對照關閉 sample shading、開啟且 minSampleShading 為 0.5 / 1.0。避免使用會強制逐樣本執行的內建值 | PS invocations/pixel、covered samples、resolve bytes。記錄實際執行次數，0.5 只規定下限 |
| 56 | 4 | 關閉 depth，預填 stencil 後畫同一個全螢幕三角形。對照全通過、全拒絕、半屏通過、棋盤格 50% 通過。PS 無 discard、深度輸出或副作用 | stencil reject、PS invocations、helper lanes、每個通過像素的 cycles。兩種 50% 圖樣應有相同通過數 |

**功能驗證與結果判讀**

- 每組記錄 `topic`、參數、seed、有效工作量、資源大小、工作提交範圍及必要功能。第 46、48、55 項先檢查 subgroup shuffle、對應 descriptor 類型的 non-uniform indexing、sampleRateShading。裝置不支援就列為跳過，保留原因。
- 功能驗證用 Mesa 26.2.2、Khronos validation 和同步驗證。以 CPU 參考值比對 buffer 或像素，浮點與插值先定容許誤差。第 43 項依 group ID 驗證更新次數，第 44 項另驗證間接命令內容與範圍。
- simulator 擷取固定工作量，移除驗證回讀，不插入時間查詢或額外等待。初始化、必要的預熱與量測區間分開標記。缺少 counter 記為 N/A，缺少架構模型時不作該項歸因。

### P4 穩態吞吐、跨幀相依與硬體利用率

第 01、41 項已能觀察相鄰幀的 VS、PS、CS 重疊。P4 先看 GPU 穩定運作後能有幾幀同時發射指令，再看資料晚兩幀或四幀才用到時，排程器能否利用中間的空檔。

建議先跑 **57、58、61、68，共 32 組**。這四項只需要一條支援 graphics 和 compute 的 queue。先確認能否觀察多幀並行，再排查同步、載入等待和同一條 cache line 的重複請求。

| ID | 方向 | 組數 |
|---|---|---:|
| 57–60 | 穩態多幀、同步位置與提交方式 | 31 |
| 61–64 | 延遲隱藏、有效 lane 與 atomic | 28 |
| 65–68 | 資料路徑、寫入合併與 cache 共用 | 26 |
| 69–72 | 深度剔除、混色與紋理取樣 | 22 |
| 合計 | 16 個主題 | **107** |

#### 57–60　重疊能持續多久、哪一步在等

| ID | 組數 | 測法與對照 | 要看的數據 |
|---|---:|---|---|
| 57 | 8 | 固定 32 幀，每幀獨立資源、一次 submit、先 draw 再 dispatch。沿用第 30 項的平衡負載與 VS / PS / CS 各自加重，共 4 種，分別跑自由排程與跨幀 serial | 同週期發射的不同幀數、N→N+1、N→N+2、N→N+4 的九格交集、完成間距、啟動與排空成本 |
| 58 | 12 | 固定 16 幀，沿用第 41 項先 draw 再 dispatch 的順序。CS(N) 的 SSBO 由 VS 或 PS 在 N+d 讀取。d 取 1 / 2 / 4，各比較消費前的 buffer barrier 與生產後設 event、消費前等 event | 生產結束至首次消費的間隔、等待期間其他 CS 的進度、消費階段首發、batch cycles |
| 59 | 6 | 把一張 256² 圖分成 16 張獨立的 256×16 color attachment，每張各一個 draw 和一個讀圖的 CS。每畫完 1 / 4 / 16 張就處理這批，分別用精確與 ALL_COMMANDS 同步 | 第一筆 CS 啟動時間、前一批 CS 與下一批 PS 的交集、color store、重新讀入 bytes、整張圖完成時間 |
| 60 | 5 | 固定 16 幀與命令順序。以（primary command buffer 數，submit 數）跑 (1,1)、(4,1)、(16,1)、(16,4)、(16,16)。平均分配，整批提交完才由 host 等待 | 實際命令封包數、前端取指空檔、queue 空轉、首個與最後一個工作完成週期 |

**第 57 項的判讀方式**

- 每幀的 VS / PS / CS iterations 基準為 32 / 32 / 32。加重組只把指定階段改為 128。兩種排程使用相同資料和指令，serial 在幀間加 ALL_COMMANDS execution barrier。所有 command buffer 都先錄完。
- 幀從 0 編號。保留整批數據，另取依時間排序的第 5 至第 28 個完成事件，計算中間 23 個完成間距的平均與中位數，並保留原始 frame ID 以辨認亂序完成。幀完成必須涵蓋該幀全部工作。若只有 shader issue 資料，就只能報最後發射時間。
- 每個 cycle 先對同一 frame 的各 stage、各核心取聯集，再計算不同的活躍 frame 數 K。報告 K=0、1、2、≥3 各占整批週期的比例與峰值。若沒有整批起訖時間，改用首至末次發射的區間，清楚標示分母。**同一幀有三個 stage 同時發射，K 仍是 1。**
- 驗收時，serial 的 K≥2 應為零。32 幀在 d=1 / 2 / 4 時各有 31 / 30 / 28 對，每對保留九格，每組合計 801 列。先核對事件數，再將相同負載的 serial 與自由排程比較。若後半段仍在變化，另延長批次確認是否進入穩態。

可先用一筆合成 trace 驗證 K。在 `[0,12)` 內，幀 0 的 VS 在 `[1,5)`、PS 在 `[3,7)` 發射，幀 1 的 CS 在 `[4,9)` 發射，幀 2 的 VS 在 `[6,8)` 發射。K=0、1、2、3 的週期數應依序為 **4、4、3、1**。其中 `[3,4)` 只有幀 0，`[6,7)` 才有三幀同時發射。

**第 58～60 項的控制條件**

- 第 58 項固定同一條 queue。每個會被消費的輸出使用獨立 buffer，event 組每筆相依各用一個初始未設值的 event。兩路都用同一段 buffer 的 SHADER_WRITE → SHADER_READ，來源為 CS，目的為 VS 或 PS。event 緊接在生產 dispatch 後設定。晚放的 barrier 可能連中間幀的 CS 一起等，需從 trace 確認。前 d 幀讀預填歷史資料，最後 d 幀的 CS 仍照常執行。只在同一 d、同一消費階段內比較兩路輸出與週期。
- 第 59 項固定 16 個 render pass、16 次 layout transition、16 個 dispatch。每個 CS 前只轉換對應圖片，保留 COLOR_ATTACHMENT_WRITE → SHADER_READ。精確組使用 COLOR_ATTACHMENT_OUTPUT → COMPUTE_SHADER。依原座標拼回整張圖，比對 CPU 參考值。
- 第 60 項前 3 組隔離 command buffer 邊界，後 3 組隔離 submit 邊界，兩者共用 (16,1)。用命令序號映射邏輯幀。若重播器合併提交，記錄實際提交數，不從 Vulkan 呼叫數推算前端成本。

#### 61–64　Shader 有多少工作能填補等待

| ID | 組數 | 測法與對照 | 要看的數據 |
|---|---:|---|---|
| 61 | 8 | 每 lane 固定一次 SSBO load、64 步整數更新及一次使用載入值的運算。將 0 / 4 / 16 / 64 步獨立更新放在 load 與首次使用之間，其餘移到 load 之前。工作集各用 64 KiB / 8 MiB | ISA 中實際相隔指令數、等待資料的 scoreboard cycles、ready waves、cycles/load |
| 62 | 6 | 取 CS 實際 subgroup 寬度 W。每組 invocation 數用 W−1、W、W+1、2W−1、2W、2W+1。固定 256 個 workgroup，每 lane 完成相同更新並輸出一筆 | 每組實際 subgroup 數、尾端有效 lane 比例、每個有效 invocation 的 cycles、resident groups |
| 63 | 8 | 做同一份輸入的篩選與壓縮輸出。保留每 8 筆中的 1 筆、連續半數、奇偶各半、全部四種遮罩。各比較每筆 atomicAdd 取得位置與 subgroup ballot 後一次保留整段位置 | 每筆輸出的 atomic 數、ballot 與前綴計數成本、有效寫入 bytes、不同通過率下的總 cycles |
| 64 | 6 | 固定 atomicAdd 次數，按每 lane、每 workgroup、全域共用三種位址分組。各比較捨棄舊值與將舊值累加成每 lane 的校驗值。兩路都寫相同大小的輸出 | ISA 是否使用回傳舊值的指令、atomic 回應流量、相依等待、每個位址完成的更新數 |

- 第 61 項延伸第 49 項。第 49 項改變獨立載入數，第 61 項固定載入數，只改能穿插多少算術工作。四組的最後結果應相同。若編譯器將 load 移到相同位置，合併等價組並保留 ISA 證據。
- 第 62 項按裝置的 local size 限制跳過不合法設定。記錄實際 subgroup 大小與有效 lane，避免把未填滿的 subgroup 當成完整工作量。第 63 項的逐筆 atomic 組可獨立執行，ballot 組需裝置支援。兩路皆核對輸出總數與排序後的元素集合，允許不同 subgroup 以任意順序取得位置。
- 第 64 項 counter 從 0 開始，每次加 1。每個位址若有 n 次更新，終值必須是 n，回傳舊值總和應為 n×(n−1)/2。使用足夠位寬累加，並將額外整數運算成本單獨列出。

#### 65–68　把 shader 請求對到實際搬移量

| ID | 組數 | 測法與對照 | 要看的數據 |
|---|---:|---|---|
| 65 | 9 | 將同一張 16 KiB、每筆 16 B 的表分別放在 UBO、唯讀 SSBO、uniform texel buffer。每條路徑各測整組同址、相鄰 lane 連續、固定置換索引。固定讀取筆數，消費每個分量 | 實際載入指令、廣播次數、每波交易數、各層 cache hit、有效 bytes/cycle |
| 66 | 4 | 固定完整覆寫 4 MiB，每次寫 4 B。重排 lane 到位址的映射，使連續 16 個邏輯 lane 每條 64 B line 各寫 1 / 4 / 8 / 16 個 word。每個 word 只寫一次 | store sectors、部分寫入、write combine、額外讀取與 writeback bytes |
| 67 | 9 | 固定 1024² 單通道影像做五點鄰域讀取，邊界 clamp。每組 64 個 invocation，形狀 8×8、16×4、32×2，各測按列、按欄、8×8 個 workgroup 分塊映射。直接讀取，先不使用 shared memory | 實際派發順序、相鄰組資料重用、每輸出像素的 L1 / L2 misses、DRAM bytes |
| 68 | 4 | 固定 1,024 個 workgroup，每組只開一個 lane 讀一筆。每 1 / 2 / 4 / 8 組共用同一條 64 B line 中不同的 word。資料唯讀，每組輸出獨立 | 不同 line 數、首次 miss、合併至未完成 miss 的請求、資料回來後才命中的請求、下層讀取數 |

- 第 65 項使用相同的 16 B 對齊、元素值及格式，檢查編譯器是否將整組同址讀取提升到迴圈外。第 66 項的 64 B 是產生位址的假設，另以 simulator 實際 sector 大小重算交易數。第 67 項改變的是工作座標映射，實際派發順序另由 trace 確認。
- 第 68 項的唯一 line 數依序為 1,024 / 512 / 256 / 128。統一初始 cache 狀態，分別記錄同一層的請求抵達、miss 配置、合併與填入時間。若只有 hit/miss 總數，就無法區分「共用一個在途請求」和「後來命中已填入的資料」。同址組數增加也會縮小工作集，應同時報告每條唯一 line 的下層讀取次數。

#### 69–72　固定覆蓋率，改變空間分布與取樣路徑

| ID | 組數 | 測法與對照 | 要看的數據 |
|---|---:|---|---|
| 69 | 4 | 預先建立恰有 50% 通過的深度圖，分別用半屏、16×16、4×4、1×1 棋盤格分布。固定全螢幕 draw、LESS、關閉深度寫入，PS 無 discard 或副作用 | 階層式深度剔除的區塊數、細粒度深度測試數、PS 與 helper invocations、depth bytes |
| 70 | 6 | 把 256² 畫面分成 16 條互不相交的帶狀區域，每區疊 16 層。每次連畫同區 1 / 4 / 16 層再輪到下一區，各做關閉與開啟 alpha blend。固定 256 次 draw、每像素圖層順序及總寫入量 | 同像素讀改寫等待、color cache 重用、blend busy、color bytes、每層 cycles |
| 71 | 4 | 固定單通道浮點紋理、mip 0 與相同的 2×2 鄰域。比較一次 textureGather 與四次 texelFetch，各做相鄰與固定亂數座標，四個樣本各乘不同權重 | 實際取樣指令、每個輸出的取樣交易、texture cache sectors、取樣等待 |
| 72 | 8 | 同一張 1024² 測試圖用 RGBA8、BC1 RGB、ETC2 RGB、ASTC 4×4 四種格式，分別測 nearest 與 linear。固定不透明、非 sRGB、相同 UV 和 LOD | 實際讀取的壓縮區塊、解碼器 busy、cache resident bytes、每個輸出的 DRAM bytes |

第 69 項先確認恰有 32,768 個像素通過 256² 畫面的深度測試，對照第 56 項 stencil。第 70 項以 CPU 參考圖逐像素檢查，開啟 blend 時 RGB 允許差 2 個量化單位。自動測試另在同一裝置、相同 blend 狀態下比對三種順序的 `image_checksum`。第 71 項核對 gather 分量順序、texel 中心與邊界處理。第 72 項先確認格式、壓縮功能及過濾支援。使用不透明的 4×4 純色區塊，ASTC 採用 void-extent 編碼。CPU 按格式解碼後計算參考色，nearest 逐值比對，linear 允許差 1 個量化單位。此圖用來比較取樣路徑與資料量，無法代表所有壓縮區塊的解碼成本。

**實作與驗收**

- 沿用固定工作量與獨立回讀。Mesa 26.2.2 只驗證功能、Vulkan 規則與同步。效能只取 simulator 的 cycle 和事件。擷取時排除初始化與驗證，不加入 timestamp query、shader clock 或額外等待。
- 先按每組比對命令數、實際 invocation、有效 bytes 與輸出。硬體功能不支援時記為跳過並保存原因。欠缺可觀測事件時記 N/A，保留能驗證的功能結果。
- `tests/issue_cycles.py` 用合成資料檢查跨距、活躍幀數與亂序完成。開啟 `VK_MICROBENCH_DEVICE_TESTS` 時，CTest 的 `simulator-p4` 會跑整份 P4 清單並核對回讀結果、工作量和命令對應。

### P5 跨幀延遲與資料重用

第 57 項用相同負載觀察穩態，第 58 項改變 CS 寫入到下一次讀取的距離。P5 想知道某一幀突然變重會拖慢後面幾幀，以及繪圖結果經 CS 處理再回到下一幀時，哪些工作仍有機會重疊。

建議先跑 **73、74、77、84，共 30 組**。前兩項直接看跨幀效果，後兩項分別檢查同一個 wave 內的迴圈長度差異，以及取回一筆資料後，附近哪些位址也能命中。這四項只需一條支援 graphics 和 compute 的 queue。

| ID | 要回答的問題 | 組數 |
|---|---|---:|
| 73–76 | 延遲會傳多遠，哪些相依可以晚一點等？ | 30 |
| 77–80 | 有效工作量相同時，哪些 lane 在等待，哪些請求能提早發出？ | 25 |
| 81–84 | 資料留在 cache 多久，一次搬移能供多少次存取使用？ | 29 |
| 85–88 | 重複的頂點資料、局部重畫和取樣位置如何改變實際流量？ | 22 |
| 合計 | 16 個主題 | **106** |

#### 73–76　單幀突發負載與跨幀資料相依

| ID | 組數 | 測法與對照 | 要看的數據 |
|---|---:|---|---|
| 73 | 8 | 沿用第 57 項的 32 幀、獨立資源與 draw → dispatch。均勻組每幀 VS / PS / CS 各做 36 步。其餘三組只改其中一個 stage，幀 0～7 仍做 36 步，幀 8 做 128 步，幀 9～31 各做 32 步。四種各跑自由排程與幀間 serial | 突發前後每幀的完成時間、按幀序等待的週期、K≥2 的比例、九格 overlap、整批週期 |
| 74 | 8 | 16 幀，每幀 draw 寫入影像 Aₙ，CS 讀圖產生歷史資料 Hₙ，下一幀的 VS 或 PS 讀 Hₙ。兩段讀取各選實際輸出或預填等值副本，合計 2×2×2 | color store 至 CS 首讀、CS 寫入至下幀首讀、VS 與前幀 CS 交集、完成間距、外存 bytes |
| 75 | 6 | 同一個 CS 後接 8 個 draw，各有獨立色彩影像。只有第 2 / 5 / 8 個 draw 的 PS 讀 CS 寫入的 SSBO，其餘讀預填副本。各比較在第一個 draw 前或實際消費者前放一次相同的 CS → PS buffer barrier | 消費前獨立 PS 與 CS 的交集、第一個 PS 首發、真正消費者的等待、尾端完成時間 |
| 76 | 8 | 兩個獨立 CS 各寫一份 SSBO，供同一個 draw 的 VS、PS 使用。調換兩個 CS 的命令順序。兩個 CS 的步數按命令順序取 (68,68) 或 (8,128)。各比較第一個 buffer 的 barrier 放在兩個 CS 之間或第二個 CS 之後 | 第一個輸入就緒至消費的間隔、VS 與第二個 CS 的交集、PS 首發、兩個 CS 的實際完成順序 |

**第 73 項要保留幀序與完成順序**

- 幀從 0 編號。前 8 幀負載一致，同一 stage 的同一邏輯位置在 32 幀共做 `36×32 = 8×36 + 128 + 23×32 = 1,152` 步。所有組沿用相同的頂點數、覆蓋率、dispatch 大小和每幀一次 submit。CPU 依每幀實際步數重算色彩影像與 CS 輸出。
- 令 Cᵢ 為幀 i 所有工作命令完成時間的最大值。若需按幀序交付，最早可交付時間為 `Pᵢ = max(C₀,…,Cᵢ)`。記錄 `Pᵢ − Cᵢ` 和 `Pᵢ − Pᵢ₋₁`，尤其是幀 8、9、10、12、16。這是模擬的依序交付限制，測試沒有 present。
- 例如 C 為 `[10,40,25,33,50]` 時，P 應為 `[10,40,40,40,50]`，兩幀提前完成卻分別多等 15、7 cycles。以幀 7 的 P 為各組原點，逐幀比較突發組與同排程均勻組的交付時間差。記錄最後一個落後的幀，若幀 31 仍落後就標示觀測結束時尚未追上。這裡測的是等量工作重新分配後的追趕情形，幀 9 起負載較輕。只有 issue 資料時，交付指標列為 N/A。

**第 74～76 項的同步與驗證**

- 第 74 項每幀各用獨立的 256² RGBA8 色彩影像和 65,536 個 uint 的 SSBO。從預填的 H₋₁ 開始，用 CPU 遞迴產生每幀參考圖和歷史資料。VS 以格子編號取值，PS 以像素編號取值。所有組都預備完整副本、保留實際寫入和 STORE，僅在同一消費 stage 內比對四組結果。兩段都使用實際輸出時，應有 16 筆圖到 CS、15 筆 CS 到下一幀的相依。
- 色彩影像在工作期間維持 GENERAL。圖到 CS 使用 `COLOR_ATTACHMENT_OUTPUT / COLOR_ATTACHMENT_WRITE → COMPUTE_SHADER / SHADER_READ`，歷史資料使用 `COMPUTE_SHADER / SHADER_WRITE → VS 或 PS / SHADER_READ`。預填副本在批次前初始化。讀副本的組別可能提前讀取，保留帶正負號的「首讀時間 − 實際輸出最後寫入時間」。只有 trace 明確記載阻塞的區間才算等待，另報告改讀副本引起的 cache 差異。
- 第 75、76 項各用一次 submit，逐一核對所有 CS 輸出與色彩影像。第 75 項每個 draw 各用一個 render pass，barrier 放在 pass 外。只在同一消費位置比較兩種放法，核對其餘七個 draw 的讀取量也相同。
- 第 76 項兩個 CS 各有 65,536 個 invocation，合計每個位置做 136 步。兩種放法都發出兩次 barrier，第二次固定在第二個 CS 後。每次都限定對應的 buffer 與消費 stage，保留 SHADER_WRITE → SHADER_READ。buffer 範圍限制資料可見性，執行相依仍可能等到先前同 stage 的其他命令。

#### 77–80　有效 lane、歸約與提早載入

| ID | 組數 | 測法與對照 | 要看的數據 |
|---|---:|---|---|
| 77 | 4 | 256 個 workgroup，每組 64 個 invocation。均勻組各做 64 步整數遞推。其餘各有一半做 16 步、一半做 112 步，長工作按連續半組、偶數位置或固定置換分配 | 每輪有效 lane mask、每個 wave 最後退出的 lane、每千次有效更新的發射數和週期 |
| 78 | 6 | 256 個 workgroup，每組 64 個 invocation 將 64 或 256 個 uint 加總。比較 shared 連續半組合併、shared 交錯索引合併、subgroupAdd 後合併各組小計 | 各層有效 lane、shared bank replay、barrier 等待、實際加法數、每個輸入的週期 |
| 79 | 6 | 16,384 個 invocation 各依序消費 64 筆 SSBO 資料，位址為 `j×16384 + id`（以 word 計）。先載入 1 / 2 / 4 / 8 / 16 / 32 筆，之後每消費一筆補一筆，直到讀完 | 實際在途載入數、load 到使用的指令距離、暫存器數、spill、resident waves、等待週期 |
| 80 | 9 | 將 1024² uint 矩陣轉置到另一個 buffer。每組 8×8 個 invocation 分工處理 T×T 區塊，T 取 8 / 16 / 32。各做直接轉置、`shared [T][T]`、`shared [T][T+1]` 三路 | 全域讀寫 sectors、shared bank conflict、同步與駐留成本、有效 bytes/cycle |

- 第 77 項每組皆為 4,096 步。第 14 項改分支方向，第 43 項改不同組的負載，此處只改同組內各 invocation 的退出時間。以 local ID 驗證逐筆結果，另從 trace 取得實際 wave 分組。
- 第 78 項每人先加總 1 或 4 筆。兩種 shared 路徑都做 6 輪，分別讓有效索引範圍逐輪減半或索引間距逐輪加倍，每輪都讓全組通過 barrier。第三路由每個 subgroup 選一人寫入小計，全組同步後由 local ID 0 加總。先查 compute subgroup 的 BASIC 和 ARITHMETIC 支援。各組以 CPU 模 2³² 的總和驗證。
- 第 79 項以 `x = 33×x + value` 逐筆累積 uint，讓 CPU 能核對消費順序。第 61 項只有一次載入，此處要檢查同時保留多筆資料是否抵消等待。以實際 ISA 核對載入順序與暫存器配置。第 80 項三路全域資料各讀寫 4 MiB，逐元素驗證 `out[y,x] = in[x,y]`，另計 shared 流量。

#### 81–84　資料重用、原子操作與 cache 填入範圍

| ID | 組數 | 測法與對照 | 要看的數據 |
|---|---:|---|---|
| 81 | 9 | A、B 為等大且不相交的工作集，大小取 64 KiB / 512 KiB / 4 MiB。各跑 A→A→B、A→B→A、B→A→A。每段單一 lane 沿相依鏈走過該集合所有 64 B line 一次 | 第二次讀 A 的各層命中率、eviction、TLB miss、cycles/load，分段報告 |
| 82 | 4 | 4,096 個 invocation 各自對一個獨占 uint 做 32 次 atomicAdd。每組 64 個 invocation，組內相鄰 local ID 的 counter 間距取 1 / 4 / 16 / 64 words，保持 16 KiB 工作集 | 每條 line 的 atomic 排隊、同時服務的不同位址數、每千次更新的交易與週期 |
| 83 | 6 | CS₀ 寫出 64 KiB / 1 MiB / 8 MiB 的 Y，CS₁ 依相同索引讀 Y 或預填等值的 X，再寫入獨立輸出。兩路皆在 Y 上放相同的 CS 寫 → CS 讀 barrier | 寫後讀的命中層級、回寫與重新載入 bytes、barrier 完成至首讀的間隔、消費端週期 |
| 84 | 10 | 256 或 4,096 個 workgroup 各開一個 lane，第一次從各自 128 B 區塊的起點讀 4 B。第二次選同一區塊的 +0 / 4 / 16 / 32 / 64 B 其中一個位移讀 4 B | 首次填入的 sector 和 bytes、第二次讀取額外請求數、命中層級、下層流量與延遲 |

- 第 81 項 A、B 各自形成閉環，三個 dispatch 之間使用相同的 CS → CS 執行相依。固定各環的起點與走訪次序，逐段核對累積值。比較 A→B→A 和 B→A→A 時，第二次 A 都在第三段，便於隔離中間插入 B 的效果。
- 第 82 項令 `s` 為間距、`q = 4096 / s`，索引為 `(id % q) × s + floor(id / q)`。每組都應恰好覆蓋 4,096 個位置，各從 0 加到 32。與第 64 項對照，可分開看多個 lane 更新同一位址，以及不同位址共用一條 line 的情形。
- 第 83 項兩路都配置並初始化 X，核對 Y 和最終輸出。第 84 項兩次讀取分屬不同 dispatch，間隔固定的 CS → CS 執行相依，按相同固定置換安排區塊，分開回讀兩份結果。先用 +0 確認是否留在 cache，再看其他位移。若前後落在不同核心、期間有逐出或預取，須分組解讀。不能只憑延遲跳變推定 line 大小。

#### 85–88　局部重畫、樣本遮罩與紋理配置

| ID | 組數 | 測法與對照 | 要看的數據 |
|---|---:|---|---|
| 85 | 4 | 一次非索引 draw 畫 256 個 16² 方格。每格 16 / 64 B 屬性，比較 256 個 instance 各畫 6 頂點、每格一筆屬性，以及單一 instance 畫 1,536 頂點、每格六份逐頂點副本 | 實際 VS invocations、頂點屬性請求、fetch bytes、資料重用與等待 |
| 86 | 6 | 預填 256² RGBA8，LOAD / STORE。固定全螢幕三角形與 128² scissor，左上角取 (0,0)、(1,1)、(8,8)。各比較 renderArea 等於 scissor 或整張圖 | 實際載入、修改、存回的 tile 數與 bytes，邊界 tile 的額外流量 |
| 87 | 6 | 固定 4× MSAA，清黑後畫白色全螢幕三角形。遮罩取 0x1 / 0x5 / 0xf，各比較 pipeline 的 pSampleMask 和 PS 輸出 gl_SampleMask[0] | PS invocations、前後段 coverage mask、各 sample 寫入量、每個有效 sample 的週期 |
| 88 | 6 | 同一份 R32_UINT 資料存為 16 層 64² 的 2D array 或 4×4 拼成的 256² atlas。各用 64² 區塊、逐列換層、逐欄換層三種順序做 mip 0 texelFetch | 每個 wave 涉及的層數、取樣交易、texture cache 與 TLB miss、有效 bytes/cycle |

- 第 85 項兩路都送出 1,536 個頂點。方格編號分別取 `gl_InstanceIndex` 或 `gl_VertexIndex / 6`。所有屬性分量都參與 flat 整數校驗值，逐格比色。另記 instance 切換與 VS 指令數，避免將兩路差異全歸給 vertex fetch。
- 第 86 項背景圖樣與新顏色保證不同。確認恰有 16,384 個像素改變，其餘 49,152 個不變。記錄 render area granularity，另從 simulator 查實際 tile 尺寸。
- 第 87 項關閉 sample shading、alpha-to-coverage 和深度測試。PS 輸出遮罩時讓 pipeline 全開。僅在驗證時以 sampler2DMS 逐像素讀回四個 sample，按 bit 檢查黑白。先確認裝置支援可取樣的 4× 色彩影像。
- 第 88 項每組恰好讀遍 65,536 個 texel 各一次，每條路徑只用一個 descriptor。逐列時令 `layer = y % 16`、`i = 256×floor(y/16) + x`，逐欄時令 `layer = x % 16`、`i = 16×y + floor(x/16)`。層內座標取 `(i % 64, floor(i/64))`，依層和座標產生唯一值逐像素驗證。

**P5 實作與驗收條件**

- 固定每組工作量與 seed。Mesa 26.2.2 只做 CPU 參考值比對、Khronos validation 和同步驗證。擷取時排除初始化和驗證回讀，不加 timestamp query、shader clock 或量測用等待。所有效能結論使用 simulator 的 cycle 與事件。
- 功能或裝置限制不符時列為跳過並保留原因。缺少可觀測事件時填 N/A。cache 測試要記錄初始狀態、實際位址映射和請求抵達順序，無法確認的硬體機制保留為待驗證假設。

### P6 ray tracing

P0～P5 覆蓋 raster、compute、memory 和排程，但完全沒碰 traversal。P6 用固定的 256×256 ray 網格和確定性場景，逐一隔離 BVH 規模、ray coherence、命中行為、alpha test、instance 數、AS build/update、ray pipeline 與 ray query 的差異，以及場景佈局對 BVH 形狀的影響。建議先跑 **89、90、94，共 12 組**。

| ID | 組數 | 測法與對照 | 要看的數據 |
|---|---:|---|---|
| 89 | 4 | coherent primary ray 打格狀平面，三角形數 512 / 8,192 / 131,072 / 524,288，ray 數固定 | traversal 步數、BVH node 存取、每 ray cycles 隨場景規模的斜率 |
| 90 | 4 | 固定 8,192 三角形和 ray 數，比較 coherent、origin jitter、隨機方向、bounce 式方向（origin 在平面上、方向朝上半球） | 同一 wave 內 ray 的路徑分歧、node cache 命中、stack 深度 |
| 91 | 4 | closest-hit 與 terminate-on-first-hit（shadow ray 式）各打全覆蓋和 1/4 覆蓋場景 | 提早結束省下的 traversal、miss ray 的成本下限 |
| 92 | 4 | opaque 幾何對照 non-opaque alpha test，candidate 接受密度 75 / 50 / 25%（以 primitive ID hash 決定） | candidate 數量、any-hit 式處理成本、被拒絕後繼續 traversal 的代價 |
| 93 | 4 | 同一個 BLAS 以 1 / 16 / 256 / 4,096 個 instance 拼滿畫面，總三角形數固定 8,192 | TLAS traversal 成本、instance transform 讀取、BLAS 重用效果 |
| 94 | 4 | AS build、rebuild、單次 update、8 輪「改頂點 + update + trace」都放進擷取區間 | build/update cycles、scratch 流量、update 後 traversal 是否變慢 |
| 95 | 3 | 同場景同 ray 比較 compute ray query、ray pipeline、pipeline 加 any-hit alpha test（密度 50%） | shader 啟動與 SBT 成本、any-hit shader 呼叫次數、兩條路徑的 traversal 差異 |
| 96 | 4 | 固定 8,192 三角形，比較均勻格狀、16 個叢集、長薄三角形、8,192 層重疊大三角形 | BVH 形狀與重疊 AABB 的影響、node 訪問數、命中距離分布 |

**判讀方式**

- JSON 的 `rays` 與 `expected_hits` 都以單輪為單位。`builds_in_window` 計算完整建置次數，`updates_in_window` 和 `tlas_updates_in_window` 分別計算 BLAS 與 TLAS 更新次數。`dispatches` 計算射線查詢派發，`animation_dispatches` 另計工作區間內的頂點修改派發。
- 第 90 項四組的命中數不同（隨機和 bounce 方向有 miss），比較時用每 ray 和每命中 ray 兩種分母，並對照第 91 項的 miss 成本下限。
- 第 94 項的 build 組以 `PREFER_FAST_BUILD` 建置 BLAS，其餘以 `PREFER_FAST_TRACE` 建置 BLAS。rebuild 組先在擷取前建立 BLAS 和 TLAS，再在工作區間內用原物件完整重建。update 組在前置階段把平面移高 0.5，animated 組每輪在區間內修改頂點，讓平面高度在 0.05 和 0 之間交替。兩組每次都依序更新 BLAS 與 TLAS，讓頂層包圍盒跟著頂點移動。
- `94-animated` 共追蹤 524,288 條射線。擷取時重用同一個輸出區，驗證時分開保留八輪結果，在工作結束後一次回讀。預期命中距離依序為 1.95、2.0 交替，單次 update 則是 1.5。
- 第 92、95 項全部對照組的平面中心一起沿 X 軸移動 -1/4096（負 1/128 格），避免射線剛好打在共邊。CPU 將交點換回平面座標後，依 `hash32(primitiveID ^ 0x9e3779b9) % 100 < density` 判定。25%、50%、75% 的預期命中分別為 16,185、32,891、49,626。命中總數差距與逐條判定相異數都不能超過 16。

**P6 實作與驗收條件**

- 固定每組工作量與 seed，不做校正、不插 timestamp query。擷取時排除上傳、setup build 和驗證回讀；效能結論使用 simulator 的 cycle 與事件。
- 裝置缺少必要功能時回傳 77 並保留原因。Khronos 驗證層與同步驗證都應無錯誤。共用 scratch 的建置屏障須涵蓋加速結構讀寫，射線查詢只使用 compute 階段，只有第 95 項的兩個 pipeline 組在屏障中指定 RT shader 階段。

## 3. 第一輪怎麼排

| 順序 | 建議實驗 | 這輪要回答的問題 |
|---|---|---|
| A | 01，四份 trace | 能否正確辨認 frame、stage、同週期發射和序列化對照？ |
| B | 02、10、21、27，各先取兩個端點 | 改變在途幀數、圖層、幾何及取樣負載，counter 是否往預期方向變化？ |
| C | 03、05、06、08、09 | 固定成本、單 stage 吞吐、算術延遲、記憶體延遲與頻寬各是多少？ |
| D | 30、31、32，其他依瓶頸選擇 | 能否用單元基準解釋混合負載？哪個相依性或資源讓重疊消失？ |
| E | 41、42、43、49 | 是相依範圍過大、共用資源競爭、工作分配不均，還是可並行的記憶體請求太少？ |
| F（P4） | 57、58、61、68 | 遠距跨幀重疊能否持續？等待源自同步位置、載入相依，還是重複的記憶體請求？ |
| G（P5） | 73、74、77、84 | 單幀延遲傳多遠？歷史資料限制哪些階段？同一個 wave 與同一條 cache line 內有多少有效工作？ |

**現有三項 rate 測試的注意事項**

1. 錄製舊測項時加上 `--fixed-passes N` 跳過校正與 timestamp query。記錄實際 draw_calls，pixel 的 draw 次數為 N × layers。
2. 舊版 triangle strip 換列時會跨回首欄。第 21 項每格用 primitive restart 分開，三種拓撲各畫 512 個三角形。
3. Pixel depth 開啟時，現有全螢幕幾何使用相同深度與 LESS_OR_EQUAL。第 25 項用兩個深度與 scissor 控制遮擋範圍，discard 變體只保留近層的一半像素。MSAA 同時記 pixel、sample、PS invocation 三個分母。
4. 目前 `shaders/tex.frag` 的取樣座標只加固定偏移。樣本累加有資料相依，下一次讀取的地址可以提早計算。第 28 項的 `28-dependent` 用上一筆取樣的 RG 決定下次地址，與 `28-fixed` 對照時再檢查編譯後 ISA。

## 4. Counter 與結果格式

先記最小必要資料，詳細事件只在定位問題時打開。若不同單元有各自 clock domain，先換到同一時間基準。若只提供每 100 cycles 的累計值，無法判定同一 cycle 同時發射。

| 範圍 | 最少記錄 | 有能力再加 |
|---|---|---|
| Run | commit、trace ID、simulator build/config、工作量參數、seed、冷熱狀態 | shader binary hash、編譯選項、核心數、queue 與引擎映射 |
| Frame | submit ID、frame ID、首個可執行與最後完成 cycle、完成工作量 | queue backlog、等待原因、各 pass 起訖 |
| Stage | frame、VS / PS / CS、issue cycle、core ID、執行指令數 | wave ID、active lane mask、resident / ready waves、stall reason |
| Memory | L1 / L2 requests 與 misses、DRAM read / write bytes | latency histogram、未完成請求數、TLB、bank、壓縮事件 |
| Graphics | input / culled primitives、covered samples、PS invocations、color / depth writes | binning、tile traffic、Early-Z、helper lanes、resolve |

**P5 跨幀與同幀分析**

```sh
python3 tools/overlap_cycles.py issues73.csv --deltas 1,2,4 --reference uniform \
  --completions commands73.csv --summary spike.json --timeline active73.csv > overlap73.csv
python3 tools/command_cycles.py p5-traces/75-draw5-late.json issues75.csv > pairs75.csv
python3 tools/command_cycles.py p5-traces/76-vs-first-skew-early.json issues76.csv > pairs76.csv
```

第 73 項將同一排程的均勻組和突發組放入同一份 issue CSV，另將所有命令的完成事件按相同的 `run_id` 放入完成 CSV。範例的均勻組 ID 是 `uniform`。指定 `--reference` 後，工具以各自幀 7 的依序交付時間為原點，輸出逐幀的 `delay_vs_reference_cycles`、最後落後的 `last_delayed_frame` 和批次結束時的 `still_behind`。未提供完成事件時省略 `--reference` 和 `--completions`，保留 `--summary` 分析發射資料。

- 第 73～76 項沿用第 57～60 項的 `command_map`，另記各命令的角色、輸入來源、相依的命令和消費 stage。第 73 項要將完成事件按 `frame_id` 還原，另存每幀的 `completion_cycle`、`in_order_cycle`、`in_order_wait_cycles` 和 `in_order_gap_cycles`，見摘要的 `in_order` 陣列。
- 第 75、76 項是同幀命令間的交集，需在 issue 事件補上 `command_buffer_id`、`command_index`，配合 `run_id`、`submit_id` 找到指定的 draw 或 dispatch，再按命令和 stage 計算。`tools/command_cycles.py` 讀取單組 manifest 和該組的 issue CSV，輸出每個 CS 對 VS、PS 的交集。`reads_dispatch` 表示該 stage 直接讀取該 dispatch 的輸出。第 75 項另有 `before_consumer` 列，先聯集消費者之前各 draw 的 PS，再與 CS 取交集。缺少命令識別資訊時，個別命令的交集記為 N/A。
- 第 81、83、84 項按 dispatch 分段記錄，以免整批平均掩蓋第二次存取的差異。

分析第 57、58、60 項時，可從 simulator 匯出 `issue.csv`，再用下列命令產生跨距矩陣、活躍幀時間軸及摘要。若只有發射資料，省略 `--completions commands.csv`，摘要會保留最後發射時間，略過完成間距與吞吐量。

```sh
python3 tools/overlap_cycles.py issue.csv --deltas 1,2,4 \
  --timeline active.csv --summary summary.json --completions commands.csv > overlap.csv
```

- `issue.csv` 可同時提供 `batch_begin_cycle` 和 `batch_cycles`，讓 K 的分母涵蓋整批空檔。若沒有絕對起點，`window_basis` 為 `issue`。摘要依 `run_id` 列出 `peak_active_frames`、`active_cycles` 和 `active_fraction`。
- `commands.csv` 每個工作命令一列，將 simulator 的完成邊界（不含該 cycle）和 `run_id` 加到 `command_map` 的四個索引。各索引從 0 起算。`submit_id` 含前置上傳，`command_buffer_id` 只算工作批次的 primary buffer，`command_index` 在各 buffer 內只計 draw 與 dispatch。先核對命令齊全，再取每幀最後一筆完成時間。第 57 項另輸出 `middle_gap_cycles`、平均值和中位數。第 59 項只有一幀，按 `strip` 分析同幀相依。

| 用途 | 建議欄位 | 主要檢查 |
|---|---|---|
| 57、58 跨幀結果 | 在原有九格結果加 `frame_delta` 與 `frame_to` | `frame_to = frame_n + frame_delta`，跨距 1 必須重現原結果 |
| 57 活躍幀時間軸 | `run_id,begin_cycle,end_cycle,active_frames,cycles` | 每段使用半開區間，包含空檔，所有區間長度合計須等於觀測長度 |
| 命令完成輸入 | `run_id,frame_id,submit_id,command_buffer_id,command_index,completion_cycle` | 每筆工作可追溯至邏輯幀，保留亂序完成事件 |

建議的分析輸入，每列代表同一 frame、stage、core 上連續的 issue 區間。結束 cycle 不含在區間內，缺少的 cycle 不補滿。

```csv
run_id,frame_id,submit_id,stage,core_id,begin_cycle,end_cycle
```

用 `python3 tools/overlap_cycles.py issue.csv > overlap.csv` 產生跨幀輸出。序列化對照可加 `--serial` 檢查順序。輸入可多附一欄 `batch_cycles`，省略時輸出留白。每組 frame pair 保留九列。若只回報平均，偶發的 overlap 或長尾延遲會消失。

```csv
run_id,frame_n,frame_next,stage_n,stage_next,issue_n_cycles,issue_next_cycles,overlap_cycles,overlap_pct,same_core_overlap_cycles,batch_cycles
```

- 吞吐同時報每核心與全晶片，註明分母是整批 cycles 或該單元 busy cycles。FMA 的 instruction 數和 FLOP 數分欄。
- 比較頻寬時區分 shader 請求量、cache line 搬移量、DRAM 實際流量。copy 的有效讀和寫各算一次。
- 固定工作量才能比較 speedup。正確性檢查放在計量區間外，例如驗證 buffer checksum 和完成的 invocation 數。真實讀寫相依一律使用合法同步。
- 若 simulator 是確定性的，同設定先重播兩次核對，再跑參數掃描。若排程帶隨機性，記錄多個 seed、逐筆結果與中位數。長尾分位數需有足量樣本，四幀只用來定位事件。

## 5. 怎麼從現象挑下一個測試

| 觀察 | 優先排查 |
|---|---|
| serial 也有跨幀 issue | 查 frame 分界、cycle 時脈域、barrier scope、重播是否漏命令 |
| 兩幀都在途，卻沒有同時發射 | 看 ready wave、queue 排程與單核心發射限制；再做 07、13、33 |
| 同時發射增加，batch 沒有變快 | 比對 06、09 的飽和點，再用 31 區分 ALU、頻寬與 cache 競爭 |
| 只有 PS(N) × VS(N+1) 消失 | 比對 binning / raster 分段、attachment 依賴和 tiler 資源；跑 30、32、38 |
| 多放 frame 後速度變慢 | 看 L2 工作集、TLB、tile spill 與資源重用等待；跑 16、17、34、39 |
| 調 shader 迴圈次數，cycle 卻幾乎不變 | 先查 ISA、活躍 lane 和結果是否被消去，再看前端固定成本與其他單元瓶頸 |
| 相鄰幀有重疊，長批次仍有週期性空檔 | P4 第 57、58、60，對照 K=0 區段、event 等待與提交邊界 |
| 記憶體讀取量下降，載入等待卻增加 | P4 第 61、68，區分相依等待、在途 miss 合併與真正的 cache hit |
| 通過像素數相同，PS 或混色成本不同 | P4 第 69、70，查深度剔除粒度與同像素讀改寫等待 |
| 一幀變重，後面多幀一起延遲 | P5 第 73、74，分開看幀序等待和實際資料相依 |
| VS、PS 需要的資料已分別就緒，卻同時才開始工作 | P5 第 75、76，查 barrier 位置與消費 stage |
| 提早載入後仍在等資料 | P5 第 79、81、84，查 spill、逐出和每次填入範圍 |
| 只改一小塊畫面，色彩影像流量仍很高 | P5 第 86，核對 renderArea、scissor 與實際載入和存回的 tile |
