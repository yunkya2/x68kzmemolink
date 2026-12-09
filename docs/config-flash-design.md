# フラッシュ設定と service 0 API

設定ファイルの書式・項目・既定値・時刻変換は [接続設定](configuration.md)、
X68kコマンドの使い方は [zremotecli](zremotecli.md) を参照。
本書は保存形式とサービスAPIの契約を示す。

## 1. 保存形式

フラッシュ末尾の4 KiBセクタ2個をA/Bスロットとして使う。その直前の2セクタはBLEボンド情報の保存領域とする。
位置はPICO_FLASH_SIZE_BYTESから計算する。Pico 2 W（4 MiB）では0x3fe000と0x3ff000、Pico W（2 MiB）では0x1fe000と0x1ff000。
cmake/check_flash_size.cmake がファームウェアbinのサイズを検査し、BLEボンド情報と設定の領域への侵入を防ぐ。
x68kzremotedrvの0x1f0000から始まる形式は読み込まない。

### 1.1 スロット形式

スロット（4 KiB）の内容:

| 位置 | 幅 | 内容 |
| --- | --- | --- |
| 0 | 16 | マジック `MemoLinkConfig` と NUL 埋め |
| 16 | 2 | 形式のバージョン（1） |
| 18 | 2 | 本体のバイト数 |
| 20 | 4 | 世代番号（書き込むたびに +1） |
| 24 | 4 | 本体の CRC32 |
| 28〜 | 可変 | 本体: 項目の並び（項目番号 1 バイト + 長さ 1 バイト + 値） |

- 項目を番号付きの並びにして、未知の項目は読み飛ばす。項目を増やしても古いファームウェアで読めるようにし、バージョンを上げる必要を減らす。
- 数値（長さ、世代番号、CRC）は、フラッシュを直接読むので、2 / 4 バイト境界に置く。

### 1.2 保存と復元

- 読み出し: 両スロットのマジックと CRC を確認し、有効なもののうち世代番号が新しい方を採用する。どちらも無効なら「設定なし」とする。
- 書き込み: 現在使っていない側のスロットを消去し、新しい世代番号で書き込む。書き込み後に読み戻して CRC を確認してから有効とみなす。途中で電源が切れても、古いスロットが残る。
- 消去（`FLASHCLEAR`）: 両スロットを消去する。失敗時は残存スロットと世代を再取得し、次の保存で有効なスロットを上書きしない。

### 1.3 項目ID

| ID | 項目 | 最大バイト数 |
| --- | --- | --- |
| 1 / 2 | WIFI_SSID / WIFI_PASSWORD | 32 / 63 |
| 3 / 4 | SMB2_SERVER / SMB2_USERNAME | 63 / 63 |
| 5 / 6 | SMB2_PASSWORD / SMB2_WORKGROUP | 63 / 31 |
| 7 / 8 | TADJUST / TZ | 7 / 63 |
| 9 | REMOTEUNIT | 1（空欄は0台、または0〜7） |
| 10 | TOOLSDRIVE | 1（空、0、1。未設定・空は有効） |
| 11 | TIMESYNC | 0（0=自動同期しない、1=自動同期する） |
| 12 | MIMIC | 0（空、0、1。未設定・空は無効） |
| 13 | MIMICPAD | 0（空、0、1。未設定・空は無効） |
| 14 | USBID | `0`（デフォルト）または `1`（X68000Z） |
| 15 | MIMICNAME | 最大29（ASCII表示文字。空は `MemoLinkZ`） |
| 16～22 | REMOTE0～REMOTE6 | 各127 |

service 0のSMB項目の定数名はVD_CFG_SMB_SERVER等、config.txtの公開名はSMB2_SERVER等。
項目IDはinclude/vd_command.hのVD_CFG_*を直接使用し、TZはVD_CFG_TZ（8）として公開する。
保存済み設定に TIMESYNC がない場合は既定値の `0` を使う。GETINFO の `GETINFO_FLAG_NO_TIMESYNC` が立つと、ドライバは起動時の時計設定を省略する。GETINFO の日時は返し続け、手動同期に使える。

## 2. 設定API

| コマンド | 内容 |
| --- | --- |
| `CMD_GETCONFIG`（0x01） | 項目（`VD_CFG_*`）の値を返す。`source` が `VD_CFG_SAVED` ならフラッシュ（なければ既定値）の設定＝次回起動で使う値、`VD_CFG_RUNNING` なら現在動作中の設定。パスワードも実際の値を返し、未設定なら空 |
| `CMD_SETCONFIG`（0x02） | 項目を設定して、すぐフラッシュに保存する（保存済みの設定に対する読み出し・変更・書き込み。続けて設定しても積み重なる）。保存だけでは動作中設定は変えない。再起動または対象グループの明示的反映で適用 |
| `CMD_GETSTATUS`（0x03） | ネットワーク状態（`VD_NET_*`）、ユニット数、フラグ（`VD_STAT_PENDING`: 保存済みと動作中に差、`VD_STAT_SAVED`: 設定保存済み、`VD_STAT_TOOLS`: ツール有効、bit4〜6: 接続段階 `VD_PHASE_*`、0は段階なし） |
| `CMD_FLASHCLEAR`（0x05） | フラッシュの設定を消去する（動作中の設定は変わらない） |
| `CMD_REBOOT`（0x06） | 応答を返してから約 300 ms 後に再起動する |
| `CMD_WIFI_SCAN`（0x10） | 周辺の Wi-Fi アクセスポイントを検索する（SSID、RSSI、暗号化の有無。最大 16 件、電波の強い順）。Wi-Fi の設定が空でも使える |
| `CMD_SMB_ENUM`（0x20） | 保存済みの SMB 設定のサーバから、ディスク共有の名前を列挙する（最大 16 件、各 63 文字まで）。隠し共有と ASCII 以外の名前の共有は除く |
| `CMD_SETRMTDRV`（0x21） | 既存ユニットのパスを検証・保存して即時変更。空文字列は解除。ドライブ数と他ユニット番号は維持 |
| `CMD_APPLYCONFIG`（0x22） | 保存済みのWi-Fi（1）・SMB（2）・時刻（3）グループだけを動作中設定へ反映。接続変更は応答後に再接続 |
| `CMD_SMB_LIST`（0x23） | `CMD_SMB_ENUM` と同じ接続条件で、指定した共有内のサブディレクトリ名を列挙する（共有名と共有内パスはCP932、区切りは `/`）。応答は末尾が `/` のNUL終端名を並べ、空名で終わる（最大1024バイト。CP932に変換できない名前とあふれた分は除く）。共有やパスが存在しなければ `VDERR_EINVAL` |

- 0x04 は予約（元実装の `CMD_FLASHCONFIG` 相当は不要。`CMD_SETCONFIG` が保存まで行う）。
- 項目IDと上限は1.3節の表を参照。値の格納領域はNUL終端を含め128バイト（`VD_CFG_VALUE_MAX`）。
- 応答の先頭は `int8_t status`（`VDERR_OK`=0、`VDERR_EIO`=-1、`VDERR_EINVAL`=-2、`VDERR_EBUSY`=-3、`VDERR_ENET`=-4）。要求が構造体より短いときは `_DOSE_ILGFNC`。`CMD_SETRMTDRV` は構造体長の一致とパスのNUL終端、`CMD_APPLYCONFIG` は2バイト長とグループ番号も検査する。
- 検証: REMOTEUNITは空文字列または1桁の0〜7。未知の項目、0x20 未満の文字、項目ごとの長さの上限超過は `VDERR_EINVAL`。ネットワークパスは起動時とマウント変更時に検査する。
- 排他: 設定の保存・消去・`CMD_SETCONFIG` は `config_file.c` のミューテックスで直列化する（`config.txt` の保存と共通）。
- 応答は SCSI 通信路・ZUSB（[zusb-design.md](zusb-design.md)）とも同じ service 層を通るので、輸送層による違いはない。
- 保存は同期的に実行する。

- `CMD_WIFI_SCAN`・`CMD_SMB_ENUM`・`CMD_SMB_LIST` はネットワークタスクが実行する（呼び出し側のサービスは完了まで待つ）。ネットワークタスクは、設定が空・無効でも常駐してこの要求を待つ。CYW43 の初期化は起動時の BLE MIDI 準備でも行う。
- `CMD_SMB_ENUM` は、起動後にまだ反映されていない保存済みの設定（Wi-Fi・SMB）で動く。Wi-Fi が未接続なら、保存済みの SSID とパスワードで接続してから、`IPC$` に接続して共有を列挙する（保存済みの設定が空なら `VDERR_EINVAL`、接続に失敗したら `VDERR_ENET`）。SMB接続とは別に、列挙開始後の応答処理へ最大15秒を割り当てる。 列挙中にSMB接続が切断された場合は、制限時間内に新しい `IPC$` 接続で一度だけ再試行する。この間は USB のサービスタスクも待たされる。
- ZUSB のタイムアウトは 30 秒（`transport/zusbcomm.c`）なので、Wi-Fi 接続を伴う `CMD_SMB_ENUM` が長引くと ZUSB 側がタイムアウトすることがある。

## 3. 反映と排他

動作中設定はstruct ml_configとしてRAMに保持する。保存済み設定は次回起動用で、
CMD_SETCONFIGは保存専用。CMD_APPLYCONFIGは指定グループを動作中設定へ反映し、接続変更は非同期で再接続する。CMD_SETRMTDRVは既存ユニットのマウントを検証・保存して即時変更する。詳細は [zremotecli](zremotecli.md) を参照。
GETSTATUSのPENDINGは保存済みと動作中の差を示す。GETSTATUSのunitsはSMB実数、flagsのbit2（VD_STAT_TOOLS）はツールの有効状態を返す。全体台数はGETINFOのunitで返す。台数は今回の起動で固定し、保存済みREMOTEUNITとは区別する。ネットワーク状態は未接続（0）、接続中（1）、共有準備済み（2）、Wi-Fi接続済み・SMB未設定（3）。

config_file.cのg_lockが保存・消去・項目変更を直列化する。
フラッシュのerase/programはflash_safe_execute内で行う。XIP利用や割り込みが制限されるため、

config.txt経由では、最後のデータ書込みから2秒後にSDタスクが長さと内容を検証し、
変更があればremote_semを最大15秒待ってSMB処理との競合を避け、保存して再起動する。
保存専用のCMD_SETCONFIGはg_lockで直列化する。CMD_SETRMTDRVとCMD_APPLYCONFIGはnetworkタスクへ依頼し、remote_semも取得して反映する。

config.txtはPCへ接続した単体設定用で、起動時の設定を基に生成する。
X68000Zへ接続している間はservice 0の設定コマンドを使い、両経路の同時編集は想定しない。
一時ファイルを作ってrenameするエディタは固定FATでは使えない。既存ファイルへ上書きする。
保存エラーは標準出力へ出し、UARTと、保持領域に余裕があればlog.txtで参照できる。

## 4. リソースと検証

保存時の4 KiBスロット画像はヒープへ一時確保する。ヒープはSMB・lwIP・FreeRTOSと共有する。
パスワードはフラッシュに平文で保存し、config.txtの表示時に伏せる。設定取得APIは実際のパスワードを返し、設定画面で伏せ字表示する。暗号化は行わない。
ホストテストはスロット選択・CRC・失敗時の復元・項目・テキスト変換を検証する。
