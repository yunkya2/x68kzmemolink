# Pico側の関数一覧

[ソースと I/O 経路の図](server-source-flow.md)に対応する関数索引。ファイル名は `src/` を基準とする。`external/` 配下のファイルはリポジトリのトップからのパスで示す。`static` 関数も含め、Picoファームウェアに組み込むプロジェクト管理の C ソースと、`x68kserremote` から取り込むサービスの関数を列挙する。FatFs、TinyUSB、FreeRTOS、libsmb2、Pico SDK の内部関数、および X68000Z 側で動く `driver/` は対象外。

## 起動・USB

### [main.c](../src/main.c)

| 関数 | 役割 |
| --- | --- |
| `main` | 標準出力とログ取得を有効化し、フラッシュ設定とTZを初期化してからUSBタスクとFreeRTOSを開始する。 |
| `usb_task` | SD検出ピン・remote_semを準備し、service 0/1/2を登録する。net-service・net-closeタスクと、Mimic有効時はBLE MIDIブリッジを開始してからnetwork・sdタスクとTinyUSBを開始し、USBイベント・BLE MIDIの入力・ZUSBを同じループで処理する。 |

### [usb_descriptors.c](../src/usb_descriptors.c)

| 関数 | 役割 |
| --- | --- |
| `tud_descriptor_device_cb` | TinyUSB にデバイス記述子を渡す。 |
| `tud_descriptor_configuration_cb` | MSC、ベンダ（ZUSB）、HID キーボード・マウス・ゲームパッドの 5 つのインターフェースの構成記述子を渡す。 |
| `tud_hid_descriptor_report_cb` | HID キーボード・マウス・ゲームパッドのレポート記述子をインスタンス番号に応じて渡す。 |
| `tud_descriptor_string_cb` | 言語、製造元、製品名、Pico 固有 ID を使ったシリアル番号などの文字列記述子を作る。 |

### [usb_msc.c](../src/usb_msc.c)

| 関数 | 役割 |
| --- | --- |
| `tud_mount_cb` | USB の構成完了時刻を記録する（診断用）。 |
| `tud_umount_cb` | USB 切断時に書き込み途中の状態と取り出し状態をリセットする。 |
| `tud_msc_inquiry_cb` | MSC のベンダー名、製品名、版番号を返す。 |
| `tud_msc_test_unit_ready_cb` | LUN0・未取り出し・固定ルートの公開準備を確認する。SDやネットワークの初期化完了は条件にしない。 |
| `tud_msc_capacity_cb` | 仮想 FAT32 のセクタ数と 512 バイトのセクタ長を返す。 |
| `tud_msc_is_writable_cb` | LUN 0 の書き込み可否をボリューム状態から返す。 |
| `tud_msc_start_stop_cb` | 取り出し時に HDS を同期し、取り出し状態を更新する。 |
| `failure` | 下位層のエラーを SCSI sense に変換し、MSC の失敗値を返す。 |
| `valid` | LUN、準備状態、LBA、セクタ内オフセット、要求サイズを検査する。 |
| `tud_msc_read10_cb` | USB READ(10) を `ml_storage_read` の 512 バイト読み出しへ変換し、要求された範囲を返す。 |
| `tud_msc_write10_cb` | USB WRITE(10) の分割片を 512 バイトにまとめ、`ml_storage_write` へ渡す。 |
| `tud_msc_scsi_cb` | 追加 SCSI コマンドを扱う。同期コマンド `0x35` は `ml_storage_sync` に渡す。 |

## 仮想 FAT32 と microSD

### [storage.c](../src/storage.c)

| 関数 | 役割 |
| --- | --- |
| `open_image` | 実カードのファイルを開き、実サイズを返す。同一パスのハンドルを共有し、読取り専用を区別する。不在は-2、その他の失敗は-1。 |
| `backend` | SDイメージ要求はSDタスクへ依頼し、通信イメージはremote_disk、ログはdebug_log、設定ファイルはRAM上の編集バッファに振り分ける。保守ファイルの上書きは消去要求として記録する。 |
| `apply_erase` | SMBとの排他を取り、保守ファイルで要求された設定消去・全消去を実行する。 |
| `apply_config` | ホストが書き込んだ `config.txt` を検証し、変更があれば `remote_sem` を取ってフラッシュに保存し、再起動する。エラーは UART に出して何も変えない。 |
| `short_name` | 追加INIの8.3名を検査し、大文字エントリと小文字表示フラグへ変換する。大文字小文字の混在は拒否する。 |
| `add_extra_inis` | X68000Z直下の公開可能な追加INIを最大8個、読み取り専用でボリュームへ追加する。 |
| `setup_volume` | 両INIとconfig.txtからml_volume_init_pair_config_remote_idで仮想ボリュームを構築し、初期化前のルートとの一致を確認して公開する。 |
| `use_default_ini` | 空のpscsi割当てで、指定されたID0またはID6の通信イメージのみを生成する。 |
| `ml_storage_init` | SD未挿入ならID0、マウント不可ならID6のみ。正常カードでは両INIを読み、pscsi不在は空割当て、scsi不在は同一割当てとしてボリュームを構築する。 |
| `ml_storage_ready` | USB に公開可能な初期化状態を返す。 |
| `ml_storage_poll` | `config.txt` の最後の書き込みから 2 秒たったら `apply_config` を呼ぶ。運用中のカード抜去を検知し、その起動中の SD アクセスを失効させる。SD タスクが周期的に呼ぶ。 |
| `ml_storage_read` | ブート・ルートはキャッシュ、ログはRAMからSD初期化待ちなしで返す。他は初期化イベントを待って仮想LBAを読み出す。 |
| `ml_storage_write` | SD初期化イベントを待ち、仮想LBAを書き込む。初期化失敗時はエラーを返す。 |
| `ml_storage_zusb_submit` / `ml_storage_zusb_result` | 組み立て済みのZUSB要求をSDタスクへ渡し、処理結果をポーリングで取得する。 |
| `ml_storage_sync` | 開いている実 HDS をすべて `f_sync` し、失敗やカード抜去を通知する。 |
| `sd_access` | SDタスク内で実ファイルのseek/read/write/syncを行う。端数セクタ・読取り専用・カード失効を扱う。 |
| `sd_submit` | USBタスクからSD要求をキューへ渡し、バッファの寿命を保って完了セマフォを待つ。 |
| `sd_task` | SDの初期化と要求処理を所有し、ポーリングでカード監視・config適用・保守ファイルの消去要求を処理する。 |
| `read_ini` | INIを読み込み、不在・正常・不正/読取り失敗を区別する。 |
| `ml_storage_start` | カードに依存しない仮ボリュームからブートとルートをキャッシュし、SDイベント・要求キュー・タスクを作る。 |
| `sd_sync` | 全実イメージをf_syncし、カード状態やI/Oの失敗を返す。 |

### [volume.c](../src/volume.c)

| 関数 | 役割 |
| --- | --- |
| `le16` | 16 ビットの FAT32 フィールドをリトルエンディアンで書く。 |
| `le32` | 32 ビットの FAT32 フィールドをリトルエンディアンで書く。 |
| `fail` | ボリューム初期化の失敗理由を保存して `false` を返す。 |
| `trim` | INI のキーや値の前後の空白を取り除く。 |
| `normalize` | HDS パスを正規化する。相対パスは `/X68000Z/` 基準とし、区切りと `.` / `..` を処理する。 |
| `add_node` | 固定11バイトの8.3名、小文字表示フラグ、親とバックエンドを持つノードを追加する。 |
| `parse` | 指定されたpscsi/scsiセクションのIDを解析する。pscsiは実パスを正規化し、scsiは値を保持する。ID6は通信イメージ用に無視する。 |
| `dirent` | 32 バイトの FAT ディレクトリエントリを組み立てる。 |
| `erase_name` | 保守用バックエンドから公開する長いファイル名を返す。 |
| `erase_text` | 初期化ファイルの説明文を返す。 |
| `long_entry` | 固定ASCIIの保守ファイル名からLFNエントリとチェックサムを生成する。 |
| `directory` | ラベル・ドット・固定8.3名・NTResの小文字表示フラグからディレクトリセクタを生成する。保守用のeraseファイルだけはLFNも生成する。 |
| `node_for` | 仮想 LBA が属するノードと、そのファイル内セクタ番号を求める。 |
| `ml_volume_init` | pscsiだけを入力し、configなし・通信ID6で初期化する。scsiは同じ割当てを生成する。 |
| `ml_volume_init_config` | pscsi入力、configサイズ、通信ID6で初期化するラッパー。 |
| `ml_volume_add_x68000z_file` | SDハンドルを持つ追加ファイルをX68000Z直下へ置き、専用クラスタを割り当てる。 |
| `ml_volume_read` | ブート・FAT・ディレクトリ・両生成INIを生成する。実ファイル・通信・設定・ログはコールバックへ渡す。 |
| `ml_volume_write` | 管理領域・生成INI・ログ・未割当領域等を破棄して成功応答する。configの長さだけをルートから取得し、config内容・保守ファイルのデータ上書き・実イメージ・通信はバックエンドへ渡す。 |
| `ini_line` | 生成INIにID割当ての1行を追加し、バッファ上限を確認する。 |
| `native_extension` | scsi実ファイルの拡張子を8.3用に検査し、ASCII英数字1～3文字を大文字化する。 |
| `image_node` | SCSI番号を固定8.3名にし、指定ディレクトリへ実イメージのノードを追加する。 |
| `ml_volume_init_pair_config_remote_id` | 両INI・configサイズ・通信IDから固定ディレクトリと全ファイルを構築し、独立したクラスタチェーンを割り当てる。 |
| `ml_volume_init_pair_remote_id` | 両INI・通信IDを指定し、configなしで初期化する。 |
| `ml_volume_init_config_remote_id` | pscsi・configサイズ・通信IDを指定し、scsiは同一割当てで初期化する。 |
| `ml_volume_init_pair` | 両INIを指定し、configなし・通信ID6で初期化する。 |
| `ml_volume_init_remote_id` | pscsiと通信IDを指定し、configなしで初期化する。 |

### [sd_spi.c](../src/sd_spi.c)

FatFs の `diskio` 実装。これらの関数が実カードのセクタへアクセスする。USB から見える仮想 FAT のセクタ番号とは別の、microSD 上の LBA を扱う。

| 関数 | 役割 |
| --- | --- |
| `present` | GP27 のカード検出信号を読む。 |
| `transfer` | SPI で 1 バイトを送受信する。 |
| `deselect` | CS を解除し、カードへダミークロックを送る。 |
| `select_card` | カードを選択してからダミークロックを送る。 |
| `wait_ready` | 制限時間内にカードが送信可能になるのを待つ。 |
| `command` | SPI モードの SD コマンドを送信し、応答バイトを受け取る。 |
| `setup_bus` | SPI と GPIO を初回に設定する。 |
| `sd_spi_reset` | SD 初期化状態、容量、アドレス形式をリセットする。 |
| `disk_status` | FatFs にカードの有無と初期化状態を返す。 |
| `disk_initialize` | SD カードの SPI 初期化を行い、容量とアドレス形式を取得する。 |
| `disk_read` | SD の 1 個以上の実セクタを SPI の CMD17 で読む。 |
| `disk_write` | SD の 1 個以上の実セクタを SPI の CMD24 で書く。 |
| `disk_ioctl` | FatFs の同期要求、セクタ数、セクタ長を扱う。 |

## ID6 通信と SMB

### [remote_disk.c](../src/remote_disk.c)

| 関数 | 役割 |
| --- | --- |
| `identity` | 通信ページのヘッダが同じ要求を指すか比較する。再送判定に使う。 |
| `ml_remote_borrow_buffers` | ZUSB 輸送層に要求・応答バッファを貸し、受信途中の要求と保持中の応答を破棄する。ZUSB の要求ごとに呼ぶ。 |
| `ml_remote_read` | ID6 の識別情報、ブートローダ、パーティション表、X68000Z 側ドライバのバイト列、設定GUI（LBA 0x100〜0x1FE）、`HUMAN.SYS`（`ml_remote_human_read` 経由）、保持中の応答ページを返す。 |
| `ml_remote_write` | ID6 へ書かれた要求ページを順序どおり組み立てる。完了時に `ml_service_dispatch` を呼び、応答を保持する。重複要求は再実行しない。 |

### [service.c](../src/service.c)

| 関数 | 役割 |
| --- | --- |
| `illegal_function` | 未対応の要求に `_DOSE_ILGFNC` のエラー応答を作る。 |
| `system_service` | service 0 のハンドラ。`CMD_GETINFO` に、日時（SMB サーバの時刻を取得できた場合のみ）、ユニット数、利用可能な service のビットマップ、バージョン、要求が届いた通信路（`flags`）を返す。あわせて設定コマンド（`CMD_GETCONFIG`、`CMD_SETCONFIG`、`CMD_GETSTATUS`、`CMD_FLASHCLEAR`、`CMD_REBOOT`）を処理し、`config_file.c` の `ml_config_*` を呼ぶ。`CMD_WIFI_SCAN`・`CMD_SMB_ENUM`・`CMD_SMB_LIST`・`CMD_SETRMTDRV`・`CMD_APPLYCONFIG` はnetworkタスクへ依頼してジョブ完了を待つ。接続設定反映後の再接続は応答後に継続する。 |
| `ml_service_init` | service 0 を登録する。 |
| `ml_service_register` | service ID（0〜7）にハンドラを登録する。起動時にだけ呼ぶ。 |
| `ml_service_bitmap` | 登録済みの service のビットマップを返す。 |
| `ml_service_dispatch` | service に対応するハンドラを呼ぶ。未登録なら `_DOSE_ILGFNC` を返す。 |
| `ml_service_dispatch_zusb` | ZUSB で届いた要求用。`ml_service_dispatch` を呼ぶ間、システム service が GETINFO の `flags` に ZUSB を立てる。 |
| `getinfo` | ユニット・登録service・プロトコル版・識別子・通信経路と、取得済みならTZ変換した日時を返す。 |
| `status_response` | 状態コードだけの2バイト応答を作る。 |
| `getconfig` | 項目と参照元を検査して、動作中または保存済みの設定値を返す。 |
| `setconfig` | 要求の値をNUL終端し、設定項目をフラッシュへ保存する。 |
| `getstatus` | 接続状態・台数・保存済み/未反映フラグを返す。 |
| `wifi_scan` | Wi-Fi検索をネットワークタスクへ依頼し、結果を応答へ入れる。 |
| `smb_enum` | 共有列挙をネットワークタスクへ依頼し、結果を応答へ入れる。 |
| `smb_list` | 要求の文字列終端を確認し、ディレクトリ一覧をネットワークタスクへ依頼する。 |

### [network.c](../src/network.c)

| 関数 | 役割 |
| --- | --- |
| `normalize_root` | 設定された共有パスを正規化し、SMB サーバ名やパス形式を検査する。 |
| `DPRINTF` | サービスコードのデバッグ出力用に提供する、何も出力しない関数。 |
| `ml_remote_time` | SMB サーバから取得した時刻に `TADJUST` を加えた現在時刻を返す。未取得なら偽を返す。 |
| `ml_remote_units` | 起動時の全体台数（SMB実数＋ツール）を返す。 |
| `ml_remote_smb_units` | 起動時のSMB台数（0〜7）を返す。 |
| `ml_remote_tools_enabled` | 起動時の設定からツールの有効状態を返す。 |
| `human_close` | ブート用に開いた `HUMAN.SYS` のハンドルを閉じる。keepalive の周期でも閉じる。 |
| `ml_remote_human_read` | 最初のリモートドライブ直下の `HUMAN.SYS` から 1 セクタを読む。ID6 の LBA 0x40〜0xFF の読み出しで呼ばれ、読めなければデータを 0 のままにする。ブートローダ専用の LBA 0x1FF では、共有準備を待って先頭セクタを読む。 |
| `ml_network_task` | SSIDがあればWi-Fiへ接続し、SMB設定と共有が有効ならそれらも接続する。設定不足でもジョブ受付を継続する。5秒ごとのリンク確認と5分ごとのSMB keepalive、検索・列挙・マウント変更・設定反映のジョブを実行する。 |
| `ml_remote_smb_service` | 検査済みのSMB要求についてmutex取得・接続状態確認後に `remote_serv` を呼ぶ。 |
| `wifi_ensure_init` | 検索等に必要なWi-Fiハードウェアを初回に初期化する。 |
| `scan_result` | Wi-Fiスキャンの結果を最大16件の一覧へ集約する。 |
| `ap_compare` | 検索結果を電波強度の順に並べるため比較する。 |
| `job_wifi_scan` | Wi-Fi検索を実行して一覧と状態を返す。 |
| `share_enum_cb` | SMB共有列挙の結果から公開対象の共有名を採取する。 |
| `job_smb_enum` | 保存済み認証情報で必要ならWi-Fiへ接続し、IPC$経由で共有を列挙する。接続準備後の列挙処理に15秒を割り当てる。 |
| `smb_prepare` | 保存済みSMB設定を読み、必要ならWi-Fiへ接続する（列挙・一覧ジョブ共通）。 |
| `job_smb_list` | 共有内パスをUTF-8へ変換して開き、サブディレクトリ名をCP932で一覧にする。 |
| `connect_roots` | 動作中設定でWi-Fi・SMBへ接続し、正規化した共有パスと時刻を準備する。 |
| `reset_unit` | 対象ユニットのファイル・検索状態を解放する。 |
| `job_mount` | 接続先を検証・保存後、対象ユニットのマウント先を切り替える。 |
| `job_apply` | 保存済みグループを反映し、接続変更では再接続を予約する。 |
| `run_job` | 要求スロットをWi-Fi検索・SMB列挙・マウント変更・設定反映へ振り分ける。 |
| `wait_or_job` | 通知待ちの間にジョブを受け付け、処理後に完了を通知する。 |
| `request_job` | USB側から1件のネットワークジョブを通知し、完了セマフォを待つ。 |
| `ml_network_wifi_scan` | 検索ジョブを依頼する公開関数。 |
| `ml_network_smb_enum` | 共有列挙ジョブを依頼する公開関数。 |
| `ml_network_smb_list` | ディレクトリ一覧ジョブを依頼する公開関数。 |
| `ml_network_mount` | 既存ユニットのマウント変更・解除ジョブを依頼する。 |
| `ml_network_apply` | Wi-Fi・SMB・時刻グループの即時反映ジョブを依頼する。 |
| `ml_network_wifi_initialized` | WiFi初期化完了をatomicで公開し、未初期化SDKへのアクセスを防ぐ。 |
| `ml_remote_state` | SMB準備済み・接続中・Wi-Fiのみ・無効の状態を返す。 |
| `ml_remote_phase` | 接続処理の段階（`VD_PHASE_*`）を返す。`CMD_GETSTATUS` が使う。 |
| `ml_network_ensure_wifi_init` | Wi-Fiハードウェアの初期化を保証する。BLE MIDIブリッジが呼ぶ。 |
| `connect_wifi` | 設定のSSIDへ最大15秒でWi-Fi接続する。 |
| `smb_enum_once` | IPC$へ接続して共有列挙を1回実行し、完了または時間切れまで待つ。 |
| `update_server_time` | SMBサーバの時刻から起動後経過時間との差を保存し、時刻を取得済みにする。 |
| `unmount_pending` | 指定ユニットにマウント解除が予約されているかを返す。 |
| `finish_unmounts` | 予約されたマウント解除を `remote_sem` 保持下で実行し、ユニットの状態と共有接続を解放する。 |

## 設定のフラッシュ保存

### [config_file.c](../src/config_file.c)

起動時とフラッシュ書き込み用の実行時の層。既定値と設定項目は [設定仕様](configuration.md) を参照。

| 関数 | 役割 |
| --- | --- |
| `flash_slot` | スロットの内容を XIP 領域のアドレスとして返す。 |
| `do_erase` | `flash_safe_execute` から呼ばれ、スロットを消去する。 |
| `do_write` | `flash_safe_execute` から呼ばれ、スロットを消去して書き込む。 |
| `flash_erase_slot` | `flash_safe_execute` でスロットを消去する。 |
| `flash_write_slot` | `flash_safe_execute` でスロットを書き込む。 |
| `set_defaults` | ワークグループ WORKGROUP、TZ JST-9、時刻補正0、標準USB ID、ツールドライブ有効、自動時刻同期・Mimic・ゲームパッド無効の既定設定を作る。 |
| `ml_config_init` | 既定値に保存済み設定を重ね、設定用mutex・TZ環境とSMB認証用ポインタを初期化する。 |
| `ml_config_get` | 使用中の設定を返す。 |
| `ml_config_flash_save` | 設定を使っていない側のスロットへ保存する。 |
| `ml_config_flash_clear` | 両スロットを消去し、失敗時は残存スロットと世代を再取得する。 |
| `load_saved` | 既定値へ保存済みスロットを重ね、次回起動時の設定を取得する。 |
| `save_locked` | 設定mutex取得済みの呼出し元からスロットを保存し、世代・使用中番号を更新する。 |
| `ml_config_set_item` | 保存済み設定に1項目を重ね、検証して即時保存する。動作中設定は変えない。 |
| `ml_config_set_mount` | ドライブ数を保持してマウント先を保存し、動作中設定を更新する。 |
| `ml_config_apply_saved` | 指定したWi-Fi・SMB・時刻グループのみ動作中設定へ反映する。 |
| `ml_config_get_item` | 動作中か保存済みの設定値を取得する。パスワードも実際の値を返す。 |
| `ml_config_pending` | 保存済み設定と動作中設定を比較し、再起動待ちかを返す。 |
| `ml_config_read_saved` | 次回起動用の設定全体を読み込む。 |
| `ml_config_in_flash` | 有効な設定スロットがあるかを返す。 |
| `ml_config_reboot` | 設定コマンドの応答後に再起動するため、watchdogの遅延再起動を予約する。 |

### [config_store.c](../src/config_store.c)

フラッシュへのアクセスを関数ポインタ（`struct ml_config_flash_ops`）で差し替えられる、スロットの形式と `config.txt` のテキスト形式の処理（ホストの単体テスト `tests/test_config.c` の対象）。

| 関数 | 役割 |
| --- | --- |
| `crc32` | 本体の CRC32 を計算する。 |
| `put16` / `put32` / `get16` / `get32` | スロットヘッダの 16 / 32 ビット値をリトルエンディアンで書き込む・読み出す。 |
| `item_dest` | 項目番号から設定内の格納先と最大長を求める。未知の項目は NULL。 |
| `put_item` | 項目（番号・長さ・値）をスロットの本体へ追加する。 |
| `trim` | `config.txt` の行の前後の空白を取り除く。 |
| `put_line` | `名前: 値` の行をテキストへ追加する。 |
| `slot_bad_reason` | スロットのマジック・バージョン・長さ・CRC を検査し、不正なら理由を返す。 |
| `ml_config_encode` | 設定からスロットの画像（ヘッダと本体）を作る。 |
| `ml_config_decode` | スロットを検証し、項目を設定へ反映する。未知の項目は読み飛ばす。 |
| `ml_config_load` | 有効なスロットのうち世代番号が新しい方を読み込む。 |
| `ml_config_save` | 使っていない側のスロットへ書き込み、読み戻して検証する。 |
| `ml_config_clear` | 両スロットを消去する。 |
| `ml_config_to_text` | 見出し・コメント・名前: 値のテキストを作る。設定済みパスワードは********で隠し、TZ/TADJUST/TIMESYNCは独立ブロックにする。 |
| `ml_config_from_text` | 見出し・コメント・`項目名: 値` 形式と `名前=値` 形式を読み、長さ等を検証して現在設定に重ねる。パスワードの********と*は保持指定。 |
| `put16` / `put32` / `get16` / `get32` | スロットヘッダの整数をリトルエンディアンで書き込み・読み出す。 |
| `ml_config_units` / `ml_config_smb_units` | REMOTEUNITのSMB台数を返し、空欄なら0を返す。ツール有無で台数を変更しない。 |
| `ml_config_tools_enabled` | TOOLSDRIVEが0以外（空欄を含む）なら有効とする。 |
| `put_text` | 見出しや説明の固定文字列を容量検査して追加する。 |
| `ml_config_item_get` | 項目IDから値を取得し、設定済みパスワードを*で隠す。 |
| `ml_config_item_set` | 項目ID・長さ・制御文字等を検査し、RAM上の項目値を変更する。 |

## BLE MIDI

### [mimic_bridge.c](../src/mimic_bridge.c)

BLE MIDI で受けたキーボード・マウス・ゲームパッドの入力を USB HID のレポートへ変換する。MIDI のチャンネルで入力の種類を判別する。診断ログは `MEMOLINK_BLE_TRACE` で有効にする（`tud_hid_report_complete_cb`、`log_gatt_packet`、`log_btstack_message` は診断ビルドのみ）。

| 関数 | 役割 |
| --- | --- |
| `keymap_find` | MIDI ノート番号に対応するキー割り当てを探す。 |
| `midi_delta` | マウス移動の MIDI 値（64 が 0）を符号付きの移動量へ変換する。 |
| `midi_data_bytes` | MIDI ステータスに続くデータバイト数を返す。 |
| `tx_fifo_used` | BLE へ送信待ちの FIFO の使用量を返す。 |
| `tx_fifo_free` | 送信 FIFO の空き容量を返す。 |
| `request_can_send_now` | ATT の送信可能通知を要求し、失敗時は再試行のタイマーを設定する。 |
| `enqueue_tx` | 送信する MIDI データを FIFO へ追加する。 |
| `enqueue_ack` | SysEx の ACK 応答を送信 FIFO へ追加する。 |
| `enqueue_capability_response` | 機能問い合わせへの応答を追加する。 |
| `enqueue_config_response` | 設定取得への応答を追加する。未対応のキーとして返す。 |
| `enqueue_bridge_link_info_response` | ブリッジ接続情報の問い合わせへの応答を追加する。未対応として返す。 |
| `enqueue_identify_response` | 識別要求への応答を追加する。 |
| `keyboard_remove` | 押下中のキー一覧からキーを取り除く。 |
| `keyboard_add` | 押下中のキー一覧へキーを追加する。 |
| `keyboard_update` | キーの押下・解放をモディファイアとキー一覧へ反映し、HID 送信を予約する。 |
| `mouse_update_button` | マウスボタンの状態を更新する。 |
| `mouse_update_delta` | 移動量とホイールを積算する。 |
| `gamepad_update` | ゲームパッドのボタンの状態を更新する。 |
| `gamepad_axis` | 方向ボタンの組から軸の値を求める。 |
| `send_gamepad` | 状態が変わっていれば、ゲームパッドのレポートを USB HID へ送る。 |
| `handle_midi_message` | ノートオン・オフとコントロールチェンジをチャンネルごとの入力処理へ振り分ける。 |
| `handle_sysex` | SysEx のコマンドを検査して応答を返す。 |
| `midi_parser_reset` | MIDI の解析状態を初期化する。 |
| `feed_midi` | MIDI のバイト列を1バイトずつ解析し、完成したメッセージを処理する。 |
| `decode_ble_midi_packet` | BLE MIDI パケットのタイムスタンプを読み飛ばし、MIDI のバイト列を `feed_midi` へ渡す。 |
| `att_read` | ATT 読み出しで CCC の値を返す。 |
| `att_write` | ATT 書き込みで通知の有効化を扱い、受信した MIDI を解析する。 |
| `send_next_notification` | 送信 FIFO の内容を BLE MIDI のパケットにして通知する。 |
| `send_next_notification_callback` | 送信可能になった時に `send_next_notification` を呼ぶ。 |
| `send_retry_handler` | 送信待ちが残っていれば再度送信可能通知を要求する。 |
| `btstack_packet_handler` | アドバタイズの開始、接続・切断、MTU の交換、送信可能の各イベントを処理する。 |
| `log_gatt_packet` | ATT・SMP パケットを診断出力へ出す。 |
| `log_btstack_message` | BTstack のメッセージを診断出力へ出す。 |
| `setup_gatt_handles` | GATT のハンドルを設定し、有効か検査する。 |
| `ml_mimic_init` | Wi-Fi ハードウェアを初期化し、BLE のスタック・GATT サービスを登録して電源を入れる。 |
| `ml_mimic_poll` | 溜まったキーボード・マウス・ゲームパッドの入力を USB HID のレポートとして送る。USB ホストからのキーボード LED（CAPS・かな）は BLE MIDI の `TARGET_RX` で Mimic アプリへ返す。`usb_sd` タスクのループから呼ばれる。 |
| `tud_hid_report_complete_cb` | ゲームパッドのレポート送信完了を診断出力へ出す（診断ビルドのみ）。 |
| `tud_hid_get_report_cb` | HID の GET_REPORT 要求に空の応答を返す。 |
| `tud_hid_set_report_cb` | キーボードのLED状態を受け取り、MimicへのBLE通知用に保留する。標準モードはOutputレポート、X68000 Z専用モードはFeatureレポート ID 10を使う。 |

## ZUSB

### [zusb_comm.c](../src/zusb_comm.c)

| 関数 | 役割 |
| --- | --- |
| `begin_request` | 要求・応答バッファを借り、フラグメントの受信を始める。 |
| `start_response` | 応答の送信位置と残りの長さを設定する。 |
| `send_error` | 1 バイトのエラー応答（`0xff`）を作る。 |
| `push_response` | TX FIFO に入る分だけ応答を書き、フラッシュする。 |
| `complete_request` | SDタスクの処理結果を検証し、応答を送信対象にする。 |
| `ml_zusb_poll` | `usb_sd` タスクのループから呼ばれ、ベンダインターフェースの受信、SDタスクへの要求投入、完了確認と応答送信、転送のタイムアウト処理を行う。 |

### [zusb_frame.c](../src/zusb_frame.c)

ホストの単体テスト（`tests/test_zusb.c`）の対象になる、要求フラグメントの組み立て。

| 関数 | 役割 |
| --- | --- |
| `be16` | ビッグエンディアンの 16 ビット値を読む。 |
| `accept_header` | フラグメントのヘッダが、受信中の要求の続きとして正しいか検査する。 |
| `ml_zusb_rx_init` | 受信状態を初期化する。 |
| `ml_zusb_rx_reset` | 受信中の要求を破棄し、新しいヘッダを待つ。 |
| `ml_zusb_rx_busy` | 要求を受信途中（または破棄中）かを返す。 |
| `ml_zusb_rx_feed` | バルク OUT のバイト列を消費し、要求の完成またはエラーで止まる。 |

### [smb2connect.c](../src/smb2connect.c)

| 関数 | 役割 |
| --- | --- |
| `connect_smb2` | 動作中の設定を使って `connect_smb2_with` を呼ぶ。 |
| `disconnect_smb2` | 接続済み共有を切断し、libsmb2 のコンテキストを破棄する。 |
| `disconnect_smb2_internal` | 管理リストの 1 件を切断・解放する。 |
| `path2share` | `共有名/共有内パス` を共有名と共有内パスに分ける。 |
| `findshare` | 管理リストから接続済みの共有名を探す。 |
| `path2smb2` | パスから既存の SMB コンテキストと共有内パスを得る。新しい接続は作らない。 |
| `connect_smb2_path` | パスに対応する共有への既存接続を再利用するか、新しい接続を作る。 |
| `reconnect_smb2` | 共有を同じコンテキスト上で再接続する（開いているハンドルが保持するポインタを無効にしないため）。 |
| `keepalive_smb2_all` | 管理中の各共有へ `smb2_stat` を送り、失敗した共有を再接続する。再接続できなかった共有の数を返す。 |
| `release_smb2` | 共有接続の参照数を減らし、最後の参照なら切断・解放する。他ユニットと共有中の接続は維持する。 |
| `disconnect_smb2_all` | 管理中の共有接続をすべて切断する。 |
| `connect_smb2_with` | 指定の認証情報とタイムアウトで共有へ接続する。共有列挙にも使う。 |

### [fileop.h](../src/fileop.h)

取り込んだ `remoteserv.c` が期待する `FUNC_*` を Picoのlibsmb2 操作へ結び付けるアダプタ。`static inline` 関数も関数として列挙する。

| 関数 | 役割 |
| --- | --- |
| `bswap16` | 16 ビット値のバイト順を入れ替える。 |
| `bswap32` | 32 ビット値のバイト順を入れ替える。 |
| `FUNC_ICONV_S2U` | ファイル名を Shift JIS から UTF-8 へ変換する。 |
| `FUNC_ICONV_U2S` | ファイル名を UTF-8 から Shift JIS へ変換する。 |
| `FUNC_FILEMODE_ATTR` | SMB のファイル種別を Human68k の属性へ変換する。 |
| `FUNC_ATTR_FILEMODE` | 属性変換は行わず、0 を返す。 |
| `FUNC_CHMOD` | 属性変更の仮実装。現在は SMB に変更を送らず 0 を返す。 |
| `FUNC_STAT` | パスのファイル情報を SMB から取得する。 |
| `FUNC_MKDIR` | SMB 上にディレクトリを作成する。 |
| `FUNC_RMDIR` | SMB 上のディレクトリを削除する。 |
| `FUNC_RENAME` | SMB 上のファイル名を変更する。 |
| `FUNC_UNLINK` | SMB 上のファイルを削除する。 |
| `FUNC_OPENDIR` | SMB のディレクトリを開く。 |
| `FUNC_READDIR` | SMB ディレクトリの次のエントリを得る。 |
| `FUNC_CLOSEDIR` | SMB ディレクトリを閉じる。 |
| `FUNC_OPEN` | SMB ファイルハンドルを開く。 |
| `FUNC_CLOSE` | SMB ファイルハンドルを閉じる。 |
| `FUNC_READ` | 開いている SMB ファイルから読む。 |
| `FUNC_WRITE` | 開いている SMB ファイルへ最大 1024 バイトずつ書く。 |
| `FUNC_FTRUNCATE` | SMB ファイルの長さを指定位置まで変更する。 |
| `FUNC_LSEEK` | SMB ファイルの現在位置を移動する。 |
| `FUNC_FSTAT` | 開いている SMB ファイルの情報を取得する。 |
| `FUNC_FILEDATE` | Human68k の日時を変換し、SMB ファイルの時刻を設定する。 |
| `FUNC_STATFS` | SMB 共有の容量と空き容量を取得する。 |

### [external/x68kserremote/service/remoteserv.c](../external/x68kserremote/service/remoteserv.c)

submodule から組み込む Human68k リモートドライブのサービス処理。ここでは Picoファームウェアのビルドで実際にリンクする関数を列挙する。

| 関数 | 役割 |
| --- | --- |
| `conv_statinfo` | SMB から得たファイル情報を Human68k の属性、サイズ、日時へ変換する。 |
| `conv_namebuf` | Human68k のパス表現をマウント先配下の SMB パスへ変換する。 |
| `conv_errno` | SMB アダプタから返る errno を Human68k のエラーコードへ変換する。 |
| `op_init` | 指定ユニットの検索・ファイル管理状態を初期化する。 |
| `op_chdir` | 指定ディレクトリが存在するか確認する。 |
| `op_mkdir` | ディレクトリ作成要求を実行する。 |
| `op_rmdir` | ディレクトリ削除要求を実行する。 |
| `op_rename` | ファイル名変更要求を実行する。 |
| `op_delete` | ファイル削除要求を実行する。 |
| `op_chmod` | 属性の取得または変更を扱う。変更側は `FUNC_CHMOD` の実装に従う。 |
| `dl_free` | 1 件のディレクトリ検索状態を解放する。 |
| `dl_alloc` | 検索キーに対応するディレクトリ検索状態を取得・確保する。 |
| `dl_freeall` | 指定ユニットのディレクトリ検索状態をすべて解放する。 |
| `dl_opendir` | ディレクトリ検索用の SMB ディレクトリを開く。 |
| `dl_readdir` | 検索条件に合う次のディレクトリエントリを読み込む。 |
| `op_files` | Human68k のファイル検索を開始する。 |
| `op_nfiles` | Human68k のファイル検索を続ける。 |
| `fi_alloc` | FCB に対応するファイル管理状態を取得・確保する。 |
| `fi_free` | FCB に対応するファイル管理状態を解放する。 |
| `fi_freeall` | 指定ユニットのファイル管理状態をすべて解放する。 |
| `op_create` | SMB ファイルを新規作成し、FCB と結び付ける。 |
| `op_open` | 既存の SMB ファイルを開き、FCB と結び付ける。 |
| `op_close` | FCB のオープン済みファイルを閉じる。 |
| `op_closeall` | 指定ユニットのオープン済みファイルを閉じる。 |
| `op_read` | FCB のファイル位置を合わせ、SMB ファイルから読む。 |
| `op_write` | FCB のファイル位置を合わせ、SMB ファイルへ書く。長さ 0 の要求は切り詰める。 |
| `op_filedate` | ファイルの日時を取得または設定する。 |
| `op_dskfre` | SMB 共有の容量と空き容量を Human68k のディスク空き情報として返す。 |
| `remote_serv` | コマンド番号を各 `op_*` へ振り分け、応答の長さを返す。 |

## ログ

### [debug_log.c](../src/debug_log.c)

| 関数 | 役割 |
| --- | --- |
| `log_out_chars` | stdio出力をログバッファへ渡すコールバック。 |
| `ml_log_init` | 空白埋めの1024バイトバッファと排他を初期化し、stdioドライバを登録する。 |
| `ml_log_append` | 排他区間内で残容量まで追記する。満杯後は起動ログを上書きしない。 |
| `ml_log_read` | 指定セクタのログを排他区間内でコピーし、範囲外はゼロを返す。 |

## ソケットサービス

### [net_service.c](../src/net_service.c)

| 関数 | 役割 |
| --- | --- |
| `trace_packet` | 診断有効時にDNS/ICMPの時刻・宛先・先頭データをUARTへ出す。 |
| `map_errno` | lwIPのerrnoをVDNET状態コードへ変換する。 |
| `map_tls` | `net_tls.c` の結果をVDNET状態コードへ変換する。 |
| `is_tls` | ソケットがTLS種別かを返す。 |
| `link_up` | Wi-Fiリンク状態を確認する。 |
| `error_response` | 状態のみの応答を生成する。 |
| `get_sock` | 使用中ソケット番号を検査してテーブル要素を取得する。 |
| `alloc_sock` | 機種別8/16枠のテーブルから空きを探す。 |
| `free_sock` | fdを退役させて制御キューへ渡す。shutdown未完了時は枠を保持する。 |
| `init_sock` | fdを非ブロッキングにし、種別と状態を登録する。 |
| `reset_all` | 全ソケットとDNS状態を解放する。 |
| `limit_wait` | 待ち時間を最大5 msへ制限する。 |
| `wait_event` | 1ソケットをpollして指定イベントの発生を調べる。 |
| `to_sockaddr` | 通信路アドレスをlwIP sockaddrへ変換する。 |
| `from_sockaddr` | lwIPのアドレスを通信路形式に変換する。 |
| `do_info` | DHCP等の現在のIP情報・MAC・ホスト名・RSSIを取得する。 |
| `do_socket` | TCP/TLS/UDP/ICMP RAWのfdを作成する。TLSは下位にTCPのfdを使う。 |
| `addr_response` | 自分または相手のアドレスを応答する。 |
| `do_bind` | ローカルアドレスへbindする。 |
| `do_listen` | TCPの接続待受を開始する。 |
| `do_accept` | 接続を受け入れ新しい番号を割り当てる。 |
| `update_connect` | pollとSO_ERRORで接続完了を確認し、成功または失敗をソケット表へ保持する。TLSではTCP接続後にハンドシェイクの完了まで接続中とする。 |
| `do_tlshost` | 接続前のTLSソケットへ、サーバ名（SNI）に使うホスト名を設定する。 |
| `do_connect` | 非ブロッキング接続を開始し、再要求では完了結果を返す。TLSでは先にセッションを確保する。 |
| `do_close` | 論理的に閉じ、fdの解放を制御タスクへ予約する。 |
| `do_shutdown` | 制御タスクに通信停止を予約し、再要求で結果を返す。 |
| `send_response` | 送信バイト数またはエラーを応答にする。 |
| `do_send` | 接続済みソケットへ送信する。 |
| `do_sendto` | 宛先付きの送信を行う。 |
| `do_recv` | 受信し、必要なら送信元も返す。 |
| `do_sockopt` | 対応するソケットオプションの設定・取得を行う。 |
| `revents_to_events` | pollイベントを通信路のフラグへ変換する。 |
| `do_sockstate` | 接続完了を更新してから状態と送受信可能情報を返す。保持した接続エラーもイベントへ反映する。 |
| `do_poll` | 指定された複数ソケットを最大5 msまでpollする。 |
| `dns_found` | 非同期DNS結果をキャッシュへ受け取る。 |
| `resolve_response` | IPv4の名前解決結果を応答にする。 |
| `do_resolve` | DNSキャッシュを参照し、必要なら非同期解決を開始する。 |
| `ml_net_service` | 専用タスクへ要求を渡す。ワーカー使用中はEAGAINを返し、INFOは常に全構造体を返す。 |
| `ml_net_reset` | 全ソケットの非同期解放をatomicで予約する。 |
| `ml_net_maintenance` | 解放要求を処理し、shutdown完了を待っている退役ソケットを再確認する。 |
| `ml_net_execute` | 予約された全解放を行い、リンク・長さを検査して各ソケットコマンドへ振り分ける。 |

### [net_tls.c](../src/net_tls.c)

lwIP のノンブロッキング fd 上で mbedTLS のクライアントを動かす。証明書はまだ検証しない。

| 関数 | 役割 |
| --- | --- |
| `bio_send` | mbedTLS の送信コールバック。fd へ非ブロッキングで送る。 |
| `bio_recv` | mbedTLS の受信コールバック。fd から非ブロッキングで受ける。 |
| `global_init` | 乱数・エントロピー・クライアント設定を初回に初期化する。 |
| `map_result` | mbedTLS の結果を `NET_TLS_*` の結果へ変換する。 |
| `net_tls_open` | 空きの TLS 枠を確保し、fd とホスト名（SNI）でセッションを作る。 |
| `net_tls_handshake` | ハンドシェイクを進める。完了済みなら成功を返す。 |
| `net_tls_read` | 復号したデータを読む。 |
| `net_tls_write` | 前回の未送信分を送ってから書き込む。レコードバッファへ入った時点で受理とする。 |
| `net_tls_pending` | 読み出し可能な復号済みバイト数を返す。 |
| `net_tls_close` | 必要なら close_notify を送り、セッションを解放する。 |

### [flash_reset.c](../src/flash_reset.c)

| 関数 | 役割 |
| --- | --- |
| `erase_all` | RAM上で実行し、ROM関数だけでフラッシュを全消去してUSBブートへ移行する。RP2040はRESET_USB_BOOT、RP2350はREBOOTを呼び、成功時は戻らない |
| `ml_flash_erase_all` | ROM関数を事前解決し、`flash_safe_execute` で全消去を開始する。排他の開始に失敗した場合のみエラーを返す |

### [remote_service.c](../src/remote_service.c)

| 関数 | 役割 |
| --- | --- |
| `request_valid` | 種別、構造体長、検索件数、READ/WRITE長を共通検査する。 |
| `ml_remote_error_response` | コマンドごとのHuman68k応答形式にエラーを格納する。 |
| `ml_remote_drive_service` | service 1の入口。ユニットを検査し、ツールはネットワーク処理の手前でローカルへ振り分ける。起動時INITではツール状態も初期化する。 |

### [tools_drive.c](../src/tools_drive.c)

| 関数 | 役割 |
| --- | --- |
| `get16` / `get32` / `put16` / `put32` | パックされたプロトコルの整数をアラインメントに依存せずビッグエンディアンで扱う。 |
| `root_path` | ルートのみを許可し、サブディレクトリへのアクセスを除外する。 |
| `name_pattern` | Human68kの分割18.3名を検索用の固定長配列へ変換する。 |
| `matches` | ファイル名と検索名を比較し、?をワイルドカードとして扱う。 |
| `find_handle` | FCB識別子に対応するオープン状態を探す。 |
| `find_search` | 検索識別子に対応する状態、または作成用の空き枠を探す。 |
| `file_info` | 固定日時・属性・サイズとファイル名またはボリュームラベルを格納する。 |
| `read_search` | 名前・属性条件に一致する項目を指定件数まで返す。終了時に検索枠を解放する。 |
| `open_file` | 読み取り専用のOPENを処理し、FCBを登録する。 |
| `ml_tools_drive_reset` | FCB・検索状態を初期化する。 |
| `ml_tools_drive_service` | ツールのファイル操作を処理し、変更要求を拒否する。 |

### [net_worker.c](../src/net_worker.c)

| 関数 | 役割 |
| --- | --- |
| `control_worker` | 制御キューのclose・shutdownを実行し、shutdown結果をatomicで公開する。 |
| `service_worker` | service 2の要求を実行して完了通知する。待機中も退役ソケットを保守する。 |
| `ml_net_start` | セマフォ・制御キュー・専用タスク2つを初期化する。 |
| `ml_network_net_request` | 空きワーカーを確保してUSBバッファを貸し、応答完了後に返却する。 |
| `ml_net_defer_close` | fdの解放を待ち時間なしでキューへ投入する。 |
| `ml_net_defer_shutdown` | shutdownを投入し、完了結果の保存先を制御タスクへ渡す。 |
