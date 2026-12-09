# ZUSB 対応の設計

状態: Pico側（`src/zusb_frame.c`、`src/zusb_comm.c`）とX68kドライバ（`transport/zusbcomm.c`）を実装済み。
実機で確認済みの項目は [検証済み項目](verified.md#通信路) を参照。
参考: x68kzremotedrv の `main-zusb` ブランチ、[x68kz-zusb](https://github.com/yunkya2/x68kz-zusb)（`ZUSB-specs.md`）。

## 1. 目的と方針

X68000 Z2 + ZUSB 対応エミュレータ（HACKER'S EMULATOR 等）では、X68k から USB デバイスを直接扱える。
この環境では、X68kとPicoの間の通信を、SCSI 通信路（[scsi-channel-design.md](scsi-channel-design.md)）の代わりに ZUSB で行う。

- ZUSB 通信には複合 USB デバイスのベンダーインターフェースを使う。インターフェース構成は [2節](#2-usb-デバイス構成本プロジェクト) を参照。
- X68k 側のドライバは起動時に ZUSB の有無とベンダインターフェースの有無を調べ、使えれば ZUSB で通信する。使えなければ SCSI 通信路を使う。
- MSC 側（仮想 FAT32、SD の HDS、ID 6 のブートローダとドライバの提供、`HUMAN.SYS` 起動）は変更しない。ZUSB の有無によらず常に動く。
- service 層（`com_service()`、`ml_service_dispatch()`、各サービスの処理）は輸送層によらず共通にする。アプリ（`tests/x68k_getinfo.c` や `zinetd.x`）は、輸送の違いを意識しない。

```mermaid
flowchart TD
    APP[アプリ / remotedrv.c] --> CS["com_service()"]
    CS -->|ZUSB 利用可| ZT[ZUSB 輸送層<br/>バルク OUT/IN]
    CS -->|ZUSB 不可| ST[SCSI輸送層<br/>通常ID6・SD未挿入時ID0<br/>LBA 0x20 / 0x200以降]
    ZT --> V[Pico: ベンダ IF]
    ST --> M[Pico: MSC IF]
    V --> D["ml_service_dispatch()"]
    M --> D
    D --> SV[service 0 / 1 / 2]
```

## 2. USB デバイス構成（本プロジェクト）

MSC・ベンダインターフェース・HID（キーボード/マウス/ゲームパッド）の composite とする（既定のVID `0xcafe`、PID `0x4025`、`usb_descriptors.c`）。[X68000Z専用キーボードモード](mimic-keyboard-mode-design.md)ではVID/PIDが変わる。同じMimic設定なら構成記述子は両モードで共通。Mimic設定による構成の違いは[有効無効設定](mimic-bridge-config-design.md)を参照。

| 項目 | 内容 |
| --- | --- |
| インターフェース | #0 MSC、#1 ベンダ（クラス 0xff、バルク IN / OUT 各1本）、#2 HID キーボード、#3 拡張 HID、#4 HID マウス、#5 HID ゲームパッド |
| エンドポイント | MSCはOUT 0x01 / IN 0x85、ベンダはOUT 0x03 / IN 0x84、HIDはIN 0x81 / 0x82 / 0x86 / 0x87を使う。RP2040/RP2350のエンドポイント数に収まる |
| VID / PID | VID は `0xcafe`、PID は composite 用の `0x4025` とした（bcdDevice `0x0302`）。ホスト OS はインターフェース構成が同じ VID/PID のドライバをキャッシュするので、構成を変えたら PID も変える。main-zusb の `0x4012` とは別の値にし、x68kzremotedrv 用デバイスと取り違えない |
| 文字列 | ベンダインターフェース用の文字列を持つ（usb_descriptors.cを参照） |
| TinyUSB 設定 | `CFG_TUD_VENDOR 1`、RX / TX バッファ。応答ストリームを書き出せる大きさにする（足りない分は空くたびに書き足す。3.2） |

HIDキーボードはレポートIDなしの8バイトのBoot Keyboard入力形式を使う。HID マウスはレポート ID 2 を使う。

HIDゲームパッドはMimic-Xの既定ジョイスティックチャンネル（MIDIステータスの下位4ビットが0）を受け取り、レポートIDなしの4バイトで送信する。 HIDレポート記述子は純正JOYCARDと同じJoystick用途・12ボタン・X/Y軸で、割り込みINの最大パケット長は64バイト、間隔は1 ms。
1バイト目のbit 1/2/4/5がB/A/L/R、2バイト目のbit 0/1がSELECT/START、3・4バイト目がX・Y軸。
軸は左・上が `00`、中央が `7F`、右・下が `FF`。同じ軸の両方向を押した場合も中央とする。
アプリのA/Bはそのまま、MDモードのX/YはL/R、STARTまたはRUNはSTART、SELECTはSELECTに割り当てる。BLE切断時は全入力を解除する。

ZUSB を使わないホストにも MSC と HID のインターフェースを公開する。検証済みの項目は [検証済み項目](verified.md#通信路) を参照。

## 3. ZUSB 輸送層のプロトコル

要求はservice番号と断片ヘッダを持ち、応答は連続ストリームとする。

### 3.1 要求フレーム

ZUSBのバルク転送にはチャネル内USBバッファ領域0x080～0xfff（3968バイト）を使う。

要求（X68k → Pico、バルク OUT）は、ヘッダ付きのフラグメントに分割して送る。ヘッダはすべてビッグエンディアンの 16 ビット × 4（8 バイト）。

| 位置 | 内容 |
| --- | --- |
| 0–1 | service ID（0〜7、SCSI 通信路のヘッダの service と同じ） |
| 2–3 | 要求データの全長 N（X68kドライバの上限は `CONFIG_DATASIZE`（15 KiB）、Pico の受信バッファは15,872バイトで、どちらも 16 ビットに収まる） |
| 4–5 | このフラグメントのデータの、要求データ内でのオフセット |
| 6–7 | このフラグメントのデータ長 |
| 8〜 | フラグメントのデータ。service 内のフォーマットは SCSI 通信路と同じ |

- ヘッダを 16 ビット単位にし 8 バイトにするのは、データの先頭を偶数アドレスに置くため（68000 は奇数アドレスのワード / ロングアクセスでアドレスエラーになる）。USB バッファ領域の先頭（オフセット 0x80）は偶数なので、ヘッダ直後のデータも偶数アドレスになる。
- 1 回の OUT 転送は、ヘッダ 8 バイトとデータを合わせて USB バッファ領域に収める。データは最大 3,840 バイト（64 の倍数）とし、N が大きければ複数の OUT 転送に分割する。
- Pico は `offset` の位置にデータを置き、`offset + 長さ == N` になったら `ml_service_dispatch()` を呼ぶ。`offset` が直前のフラグメントの続きでない場合や、service / N が最初のフラグメントと異なる場合は、受信中の要求を破棄する。
- 受信バッファは SCSI 通信路の `request[]` と共用できる（同時には使われない）。

### 3.2 応答ストリーム

応答（Pico → X68k、バルク IN）は、ヘッダなしの連続したストリームとして返す。

- Pico は `ml_service_dispatch()` が返した応答データ全体を `tud_vendor_write()` で書く。TX FIFO に収まらない分は、空きができるたびに続きを書く。
- X68k は `com_service()` の `rsize`（応答構造体の大きさ。SCSI 通信路と同じ）を、最大 3,840 バイト（64 の倍数）ずつの IN 転送に分けて受け取る。各転送の完了は、実際に転送されたバイト数（`PnCOUNT`）で確認する。
- 各 IN 転送の長さを 64 の倍数にするので、転送の境界で短いパケットは出ない。最後の転送が 64 の倍数でないときは、短いパケットで終わる。
- 未登録の service や不正な要求には、SCSI 通信路と同じエラー応答（`_DOSE_ILGFNC` 1 バイト）を返す。無応答にしない（X68k が待ち続けるため）。

### 3.3 サイズの上限

- ZUSB の 1 回の転送は USB バッファ領域（3,968 バイト）に収まる必要があるが、3.1 と 3.2 の分割により、要求・応答の全体は SCSI 通信路と同じ `CONFIG_DATASIZE`（15 KiB）を使える。このため、輸送層ごとの `CONFIG_DATASIZE` の切り替えや、x68kserremote 側の変更は不要。
- 15 KiBの要求は4つのOUTフラグメントに分割する（応答も15 KiBなら4回のIN転送）。SCSI 通信路の 512 バイト単位のページ転送より、往復の回数は少ない。

### 3.4 再試行

- ZUSB でデバイスが切断された場合（`ZUSB_ENOTCONN` / `ZUSB_ENODEV`）、main-zusb は同じ要求を再接続後に再送する。ファイル操作は冪等ではないため、本プロジェクトでは再送せず、再接続だけ行ってエラーを返す（SCSI 通信路の方針と同じ）。
- Pico 側は受信が最後のバイトから500 ms途切れると、途中のフレームを破棄してエラーを返す。

## 4. X68k 側ドライバの変更

### 4.1 輸送層の選択

`driver/scsiremote.c` の `com_service()` は、`com_init` で決めた `use_zusb` に従って、ZUSB 輸送層（`zusbcomm_service()`）と SCSI 輸送層（`scsi_service()`）のどちらかを呼ぶ。

初期化（`com_init`）での選択手順:

1. `zusb_open_protected()` で ZUSB チャネルを確保する。ZUSB が無い、または使用できるチャネルがなければ、SCSI 輸送層に決める。
2. VID / PID で本デバイスを探し、ベンダインターフェースに接続する。見つからなければチャネルを閉じ、SCSI 輸送層に決める。
3. ZUSB 経由で service 0 の `CMD_GETINFO` を発行し、応答を確認する。成功すれば ZUSB 輸送層に決める。失敗したらチャネルを閉じ、SCSI 輸送層に決める。
4. 以降、`services` のビットマップなどは選んだ輸送層から取得する。

選択はドライバの初期化時に 1 回だけ行い、実行中に動的に切り替えない。ZUSBの通信失敗時にSCSIへ切り替えることは行わない（Pico 側の状態が二重になるため）。

### 4.2 ZUSB 輸送層

- `zusbcomm.c`（main-zusb、MIT）を参考に、本リポジトリの `transport/` でZREMOTE・zremote・zinetdから共用する。`zusb.h` 等のヘッダも同様。ライセンス表記は元のものを残している。
- ZUSBのチャネルは0～7で、OPENCHP（保護付き）により確保して常駐中保持する。
- 常駐ドライバのデバイスヘッダ（`\x01ZREMOTE`）の `com_service` ポインタ（[scsi-channel-design.md](scsi-channel-design.md)）は、輸送層によらず共通。アプリは、ドライバが選んだ輸送層をそのまま利用する。ZUSB を直接使うアプリ（`zusb.x` 等）は、別のチャネルを使う。
- 複数ドライバによる同一Picoの共有は未対応。\x01ZREMOTEを1つだけ常駐させる。

### 4.3 起動

- ブートローダ（通常ID6、SD未挿入時ID0のLBA2）と `HUMAN.SYS` の読み出し（LBA 0x40〜0xFF）は、常に SCSI で行う。割り当てられたSCSI IDから起動する経路は ZUSB の有無によらず同じにする。
- ID 6 の LBA 6〜31 のドライバは、ブートドライバ形式（`CONFIG_BOOTDRIVER`）で SCSI ROM に組み込まれる。この時点でZUSB接続とGETINFOを試み、成功時にZUSB、失敗時にSCSIを選ぶ。

## 5. Pico側の変更

### 5.1 USB 記述子と TinyUSB

- `usb_descriptors.c`: 2 章のとおり composite にする（構成記述子、エンドポイント、PID、文字列）。
- `tusb_config.h`: `CFG_TUD_VENDOR` を有効にし、RX / TX FIFOを各1 KiBに設定する。FIFOに収まらない応答は `push_response` が空きに応じて書き足す。

### 5.2 ベンダ輸送層

`src/zusb_comm.c` の `ml_zusb_poll` をUSBタスクのループから呼ぶ。

```text
ml_zusb_poll():
  tud_vendor_available() があれば読み出し、フラグメントを組み立てる（3.1）
  フレームが揃ったら SDタスクへ要求を渡す
  SDタスクが ml_service_dispatch_zusb() で処理する
  完了後、USBタスクが tud_vendor_write + flush で応答を返す
```

- 要求の処理は SCSI 通信路と同じ `ml_service_dispatch()` に渡す。service 1は、ツールを `tools_drive.c` へ先に振り分ける。SMB宛てだけが `remote_sem` と接続準備の確認を行う（[I/O経路](server-source-flow.md#タスクと排他)）。
- 要求の受信・応答送信とTinyUSBの操作はUSBタスクで行う。サービス処理はMimicの設定にかかわらずSDタスクで行う。USBリセット時は処理中の応答を破棄し、SDタスクの完了後に共有バッファを解放する。
- バッファは SCSI 通信路の `request` / `response`（それぞれ 15,872 バイト）を `ml_remote_borrow_buffers()` で借りて共用する（借りる時点で、SCSI 側が保持中の応答と途中の要求は破棄される）。追加の RAM はベンダクラスの FIFO（RX / TX 各 1 KiB。RAM の都合で小さくしてあり、応答は空くたびに書き足す）だけになる。
- 要求が途中で止まった場合（最後のバイトから 500 ms）や、応答が空・大きすぎる場合は、1 バイト `0xff`（`_DOSE_ILGFNC`）を応答として返す。
- ZUSB要求開始時のml_remote_borrow_buffersは、SCSI側の受信途中状態と保持済み応答を破棄する。ZUSBがバッファを使用している間は、MSCの読み書きを再試行させる。応答送信が30秒間進まなければ、未送信部分を破棄する。

### 5.3 サービス層

ZUSB要求はml_service_dispatch_zusbを経由し、内部で共通のml_service_dispatchを呼ぶ。`CMD_GETINFO` の応答には、利用可能な輸送層は含めない（輸送層は X68k が決める）。代わりに、その要求が届いた通信路を `flags` の `GETINFO_FLAG_ZUSB`（bit 0。0 なら SCSI）で返す。表示や診断用で、ドライバの選択には使わない。

## 6. 検証

検証済みの項目は [検証済み項目](verified.md#通信路) を参照。

ZUSB APIはスーパーバイザモードで呼ぶ。常駐ドライバ経由の呼出しも同じ条件であり、GETINFOサンプル・zremote・zinetdは開始時にスーパーバイザへ移行する。
