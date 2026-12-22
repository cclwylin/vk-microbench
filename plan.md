# vk-microbench GPU simulator 測試計畫

先用 **4 個 frame、兩種 CS 順序、各一組 serial 對照**，回答「上一幀的 PS 還在執行時，下一幀的 VS 或 CS 能不能開始工作？」接著測單一單元的延遲、吞吐量和飽和點，才有基準解釋重疊後為什麼加速或變慢。

本文是實驗設計，沒有填入預估成績。時間一律用 simulator 的 cycle。VS 是 vertex shader，PS 是 Vulkan fragment shader，CS 是 compute shader。下列 counter 名稱描述需要的事件，可對應到不同 simulator 的實際欄位。

## 總數與原有測項

**全計畫共 40 個測試主題，已包含原有測項。** 其中 P0 有 10 項、P1 有 19 項、P2 有 11 項。40 項均已實作。P0、P1、P2 的預設清單合計 **373 組固定設定**（95 + 196 + 82），可執行的組數取決於裝置能力。

**原始測試與跨幀對照**共 23 組，含原本 19 組與 4 組跨幀對照。預設 `--test all` 仍只跑原本的 19 組。跨幀的九格是每對 frame 的觀察值，毋須為每格另跑一次。

| 測項 | 設定 | 組數 | 對應主題 ID |
|---|---|---:|---|
| Triangle | list / strip × 1、2、4、8、16 px | 10 | 21 |
| Pixel | RGBA8、RGBA16F、4× MSAA、depth、blend | 5 | 10、25、26 |
| Texel | 1024² nearest / linear，加上 256²、4096² linear | 4 | 27、28 |
| Overlap | CS before / after × trace / serial | 4 | 01，延伸至 02、32 |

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

## 3. 第一輪怎麼排

| 順序 | 建議實驗 | 這輪要回答的問題 |
|---|---|---|
| A | 01，四份 trace | 能否正確辨認 frame、stage、同週期發射和序列化對照？ |
| B | 02、10、21、27，各先取兩個端點 | 改變在途幀數、圖層、幾何及取樣負載，counter 是否往預期方向變化？ |
| C | 03、05、06、08、09 | 固定成本、單 stage 吞吐、算術延遲、記憶體延遲與頻寬各是多少？ |
| D | 30、31、32，其他依瓶頸選擇 | 能否用單元基準解釋混合負載？哪個相依性或資源讓重疊消失？ |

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
