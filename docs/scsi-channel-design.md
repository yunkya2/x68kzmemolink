# SCSI 通信路の仕様

状態: service 0 / 1 / 2を実装済み。実機確認済みの項目は [検証済み項目](verified.md#通信路) を参照。
ZUSBが使える環境ではドライバがそちらを選ぶ（[ZUSB仕様](zusb-design.md)）。サービス層は共通。
定義は `include/vd_scsi.h`、X68k 側は `driver/scsiremote.c`（`com_cmdres`）、Pico 側は `src/remote_disk.c`（`ml_remote_read` / `ml_remote_write`）、`src/service.c`（`ml_service_dispatch`）と `src/remote_service.c`（`ml_remote_drive_service`）が実装する。

## 1. 概要

X68k のドライバ（`scsiremote.sys`）とPicoは、通常SCSI ID6（SD未挿入時ID0）の仮想HDS に対するセクタの書き込み（要求）と読み出し（応答）で通信する。
1 セクタ 512 バイトのうち先頭 16 バイトがヘッダ、残り 496 バイトがデータ（1 ページ）。1 回の要求・応答は最大 32 ページ（15,872 バイト）。

- 要求: LBA `0x20` へページ順に 1 セクタずつ書き込む。
- 応答: ヘッダの rlba（応答の識別子）から決まる LBA から、ページ順に 1 セクタずつ読み出す。
- 応答を毎回異なる LBA で読むのは、ホスト OS のキャッシュにヒットさせないため。

## 2. 前提

- X68k 側はシングルタスクで、要求を出したら応答が返るまで他の動作はしない。
- 要求を出す箇所はドライバの `com_service`（service ID、要求、応答バッファを指定）のみ。`com_service` は初期化時に選んだ通信路（ZUSB か SCSI）へ渡し、この文書の手順は SCSI 通信路（`scsi_service`）が行う。ヘッダの組み立て、session、rlba の管理はドライバが担当する。リモートドライブ用の `com_cmdres` は、service 1 で `com_service` を呼ぶ薄いラッパー。
- Pico 側が保持する要求・応答は常に 1 件。
- 要求は冪等ではないため再送しない。応答の再読み出しだけを繰り返す。
- タイムアウトは設けず、応答が一致するまで待ち続ける。

## 3. ヘッダ（`struct vdbuf_header`）

すべて先頭から 16 バイトで、32 ビット値はビッグエンディアン。

| 位置 | フィールド | 幅 | 意味 |
| --- | --- | --- | --- |
| 0–3 | signature | 32 | `X68Z`（`VD_SIGNATURE` = 0x5836385a） |
| 4–7 | session | 32 | 直接接続で通信路を開くたびに設定する値。0 は使わない |
| 8–11 | rlba | 32 | 応答の識別子。ドライバのシーケンス番号 × 32（4.2）。LBA とは独立に増え続ける |
| 12 | page | 8 | ページ番号（0〜maxpage） |
| 13 | maxpage | 8 | 最終ページ番号（0〜31） |
| 14 | service | 8 | サービス種別 |
| 15 | 予約 | 8 | 0 |

- x68kzremotedrvのヘッダ（`session`、`seqno`、`page`、`maxpage`、`rbase8`）とは配置が異なる。signature は同じ `X68Z` なので、signature ではどちらの形式か区別できない。セクタ0の識別文字列は `X68kZMemoLink001` で、直接接続ではこれを照合する。x68kzremotedrvのファームウェア・ドライバとは混用しない。
- session は通信路を開いたときの日付・時刻（`_iocs_bindateget`、`_iocs_timeget`、`_iocs_ontime`）を混ぜた値。結果が 0 なら 1 に置き換える。
- seqno と rbase8 は廃止した。rlba が seqno と rbase8 の役割を兼ねる。
- flags は設けない。方向は書き込みか読み出しか、最終ページは maxpage、エラーは応答本体、未完了は「ヘッダが一致しない」ことで表せる。

## 4. 通信手順

### 4.1 サービス（service）

| 値 | 内容 |
| --- | --- |
| 0 | システム（`CMD_GETINFO` と設定コマンド。`config-flash-design.md` の設定API） |
| 1 | SMBリモートドライブと読み取り専用ツールドライブ |
| 2 | [ネットワークサービス](network-service-design.md) |
| 3〜7 | 予約 |

service ID は 0〜7（`VD_SERVICE_MAX` = 8）。

- service はドライバの `com_service` の引数で指定する。リモートドライブの処理（`com_cmdres`）は service 1、起動時の `CMD_GETINFO` は service 0 で呼ぶ。
- Pico は service ごとのハンドラ（`ml_service_fn`）を配列で持つ。ハンドラは起動時の初期化（`main.c`）で `ml_service_register` により登録し、動的には増減しない。`ml_service_dispatch` は service に対応するハンドラを呼ぶ。service 0（`ml_service_init` が登録）は常に存在する。
- `CMD_GETINFO` の応答の `flags` の bit 0（`GETINFO_FLAG_ZUSB`）は、その要求が ZUSB 経由で届いたことを示す（0 なら SCSI）。bit 1（`GETINFO_FLAG_NO_TIMESYNC`）はドライバ起動時の自動時刻同期を無効にする。`services` は、利用可能な service のビットマップ（bit n = service n。bit 0 は常に 1）。ドライバは初期化時に取得して保持し、存在しない service の `com_service` は呼び出さずに `_DOSE_ILGFNC` を返す。応答末尾の識別子は MLZ2、プロトコル版は2。service 1 が未登録、または公開ドライブが0台の場合は初期化エラーを返し、Human68kの組み込みをスキップする。
- Pico は、未登録の service と、service 0 の定義済みコマンド以外に、エラー応答（`_DOSE_ILGFNC`）を返す。

### 4.2 要求の送出

1. ドライバは応答の識別子（rlba）を決め、全ページ共通のヘッダに入れる。
2. LBA `0x20` へ page 0 から maxpage まで順に書き込む。

rlba の決め方:

- ドライバはシーケンス番号 `seq`（32 ビット、起動時 1）を持ち、そこから rlba と読み出す LBA を計算する。
  - rlba（応答の識別子）= `seq * 32`（`VD_RLBA_ID`）。窓を越えて増え続けるため、`seq` が 2^27 要求進むまで同じ値に戻らない。
  - 読み出す LBA = `0x200000 + ((0 - rlba) & 0x1fffff)`（`VD_RLBA_LBA`）。応答の窓は LBA `0x200000`〜`0x3fffff`（`VD_RLBA_BASE`、`VD_RLBA_WINDOW`）で、`seq` が増えるごとに 32 セクタ下がり、下端を越えるとマスクで上端へ戻る。
- 先読みは LBA が増える向きに働くため、LBA を減らす向きに進めれば、先読みで次の要求の領域に古い応答が入ることはない。
- 要求が終わったら `seq` を最後に使った値の次へ進める。

### 4.3 応答の受け取り

1. ドライバは `seq` から求めた LBA（4.2）+ page の LBA から応答ページを 1 セクタずつ読む。
2. 読んだセクタの先頭 12 バイト（signature、session、rlba）が要求のヘッダと一致し、page が期待するページ番号なら有効とする。
3. 不一致は、古いキャッシュに当たったか、応答が未完了のどちらか。どちらも同じ処理とし、`seq` を 1 進め（LBA は 32 セクタ下がる）、読み直す。このときヘッダの rlba は要求時の値のままなので、応答の識別に影響しない。
4. 最初のページの maxpage から、読むページ数を決める。

Pico は次の要求を受けるまで応答を捨てず、読み出しのたびに同じデータを返す。

### 4.4 Pico 側の処理

要求（LBA `0x20` への書き込み）:

- 次の場合は拒否する（`-1`）: LBA が `0x20` でない、signature が `X68Z` でない、page が maxpage を超える、maxpage が 31 を超える、rlba が 32 の倍数でない。
- page 0 で新しい要求を開始し、ヘッダを保持する。以降のページは、先頭 12 バイトと maxpage、service が保持したヘッダと一致し、前のページの次の番号であることを検査する。
- すでに受けたページの再書き込みは、内容が同じなら受け付け、違えば拒否する。順序違い・欠落は要求を破棄する。
- 完了済みの要求と同じヘッダの再書き込みは、再実行せず保持した応答を残す。
- 最終ページを受けたら `ml_service_dispatch` で処理し、応答を作る。応答のヘッダは要求のヘッダを複製し、page と maxpage を応答のものにする。

応答（LBA `0x200` 以上の読み出し）:

- 読んだ LBA の下位 5 ビットをページ番号とする。ホストの先読みで余分に読まれてもずれない。
- 応答が未完了、またはページが範囲外なら、signature 0、page 255 の無効な応答を返す。

その他のセクタ:

| LBA | 内容 |
| --- | --- |
| 0 | `X68SCSI1` と識別文字列 `X68kZMemoLink001` |
| 2 | ブートローダ（`driver/bootloader.S`） |
| 4 | パーティションテーブル（`X68K` と各ユニットの `Human68k`） |
| 6〜31 | `scsiremote` ドライバ本体 |
| 0x40〜0xFF | 先頭SMBドライブ直下の `HUMAN.SYS`（読み出し時にSMBから取得） |
| 0x100〜0x1FE | 設定GUI（standalone版、`tools/settingui.bin`） |

ブートローダは起動時にF1キーを確認し、押されていなければ最初のセクタを LBA `0x1FF` で要求して、共有準備を最大60秒待つ。通常の `0x40〜0xFF` の読み出しは共有準備を待たず、未準備ならゼロを返す。
通常のFAT・ルート・ローカルイメージの読み出しにはこの待機を入れない。
ブートローダはBOOTROMがd4で渡したSCSI IDをそのまま使い、Picoはイメージを書き換えない。
F1が押されている、または先頭セクタが `HU` で始まらない（共有をマウントできない、`HUMAN.SYS` を読めない）場合は、`HUMAN.SYS` の代わりにLBA `0x100` から設定GUIを読み込んで実行する（読み込み方法は `HUMAN.SYS` と同じ）。LBA `0x100` も読めなければ従来のエラーを表示して停止する。UARTの `HUMAN.SYS first read` は読出しバイト数と先頭2バイトを示す。

### 4.5 他のアプリからの利用

常駐したドライバは、デバイス名 `\x01ZREMOTE`（`CONFIG_DEVNAME`）のデバイスヘッダとして Human68k のデバイスチェーンにつながる。アプリはこの名前でヘッダを探せば、ドライバの常駐を確認でき、任意の service を呼び出せる。

1. デバイスチェーンから `\x01ZREMOTE` のヘッダを探し、割り込みルーチンのアドレス（ヘッダ +10）を得る。
2. 割り込みルーチンの 4 バイト手前のロングワードが `VD_SERVICE_MAGIC`（`0x5a535643`、"ZSVC"）なら、その 4 バイト手前のロングワードが `com_service()` へのポインタ。
3. 以降は、このポインタを関数ポインタとして C の呼び出し規約で呼ぶ。

```c
int com_service(int service, void *wbuf, size_t wsize, void *rbuf, size_t rsize);
```

戻り値は成功なら0、サービス未対応や通信失敗なら負値。サービス未対応は `_DOSE_ILGFNC` を返す。応答サイズではなく、サービス処理の結果は応答本体で判定する。`vd_service.h` の `vd_service_get()` が 2 を行う（一致しなければ `NULL`）。ポインタとマジックナンバーは `head.S` の割り込みルーチンの直前に置いてある。

## 5. 制限と懸念

- 読み直しの間隔は設けていない（待ちを挟まない）。
- ページ数の上限は 32（Pico 側バッファ約 31 KB で決まる）。

ZUSBを呼び出す可能性があるため、サービスAPIを利用するアプリはスーパーバイザモードで呼ぶ。ソケットの初期化は、zinetdの常駐時に行う [service 2のRESET](network-service-design.md) が担当する。

## 識別値と表示値

| 値 | 用途 |
| --- | --- |
| X68Z / 0x5836385a | 通信ヘッダ署名。include/vd_scsi.hとremote_disk.hで一致させる |
| X68SCSI1 | 通信イメージLBA0の先頭8バイト |
| X68kZMemoLink001 | LBA0の+16から16バイト。直接接続時に照合する |
| X68K / Human68k | LBA4のパーティション表とユニット種別 |
| NUL（末尾空白、計8バイト） | アプリがデバイスチェーンをたどる起点 |
| MemoLink-Z | GETINFOの表示用verstr。通信の版番号はPROTO_VERSION |

デバイス名とZSVCは4.5節、USBのVID/PID・エンドポイントは [ZUSB仕様](zusb-design.md)、
フラッシュのMemoLinkConfig署名は [保存形式](config-flash-design.md) を参照。
