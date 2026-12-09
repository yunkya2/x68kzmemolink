# Pico側ソースと I/O 経路

[各関数の役割](server-function-reference.md)は別の索引にまとめた。

ストレージとサービスの入口は **単一 LUN の USB MSC と ZUSB ベンダーインターフェース**。BLE MIDI 入力は [USB HID](zusb-design.md#2-usb-デバイス構成本プロジェクト) へ送る。pscsi.ini/scsi.ini と固定名のイメージは仮想 FAT32 に公開する。図中のソースパスは `src/` を基準とする（`x68kserremote/` は `external/` 配下）。以下の図は Pico上で実行される処理を示し、SMB サーバは外部機器である。

## 起動時の準備

```mermaid
%%{init: {'themeVariables': {'fontSize': '20px'}}}%%
flowchart TB
    A["main.c<br/>ml_log_init / ml_config_init<br/>ログとフラッシュ設定を初期化<br/>FreeRTOS 起動"] --> B["usb_sd タスク<br/>main.c: usb_task"]
    B --> C["SD タスク: storage.c: ml_storage_init"]
    C --> D["FatFs: f_mount / f_open / f_read<br/>実カードの pscsi.ini / scsi.ini"]
    D --> E["sd_spi.c: disk_read<br/>SPI 接続の microSD"]
    F --> EXTRA["storage.c: add_extra_inis<br/>その他の8.3名INIを追加"]
    B --> N["net_worker.c<br/>net-service / net-closeタスク"]
    C --> F["volume.c: ml_volume_init_pair_config_remote_id<br/>両INIとイメージの割当"]
    F -->|"open_image コールバック"| D2["storage.c / FatFs: f_open<br/>割当先の実 HDS"]
    D2 --> E
    B --> G["network タスク<br/>network.c: ml_network_task"]
    G --> H["CYW43 / lwIP<br/>Wi-Fi 接続"]
    G --> I["smb2connect.c<br/>共有への接続とコンテキスト保持"]
    I --> J["libsmb2 → 外部 SMB サーバ"]
    B --> BLE["mimic_bridge.c<br/>CYW43 / BLE MIDI の初期化"]
    B --> K["TinyUSB 起動・ポーリング<br/>tusb_init / tud_task_ext<br/>ml_mimic_poll / ml_zusb_poll"]
```

`main` はログを有効化し、既定値にフラッシュ設定を重ねて読み込み、TZを設定してからFreeRTOSを開始する。
usb_sd は Mimic 有効時に BLE MIDI を初期化し、ネットワークとSDを別タスクで開始する。TinyUSB は SD 初期化やネットワーク接続の完了を待たず開始する。
ブートセクタ・固定ルート（ラベル、X68000Z、log.txt、config.txt、erase）とログデータはSD初期化を待たず返す。
それ以外はSD初期化完了イベントを待つ。実カード未挿入時は通信ID0、カードがあれば通常ID6。
pscsi.iniがなくてもscsi.iniは取り込む。両入力INIや割り当てイメージの不正・読取りエラーは初期化失敗にする。その他のINIは公開可能なものを追加する。
生成後にルートの一致を検査し、実カードの構成がルートを変えないことを確認する。

## USB MSC 読み書きから各保存先まで

```mermaid
%%{init: {'themeVariables': {'fontSize': '20px'}}}%%
flowchart TB
    HOST["X68000Z / USB ホスト"] --> USB["usb_msc.c<br/>tud_msc_read10_cb / write10_cb"]
    USB --> STORAGE["storage.c<br/>ml_storage_read / write"]
    STORAGE --> VOL["volume.c<br/>ml_volume_read / write"]
    VOL -->|"FAT・ディレクトリ・両INI"| META["RAM 上で生成する仮想 FAT32 データ"]
    VOL -->|"HDS 内のセクタ"| BACKEND["storage.c: backend"]
    BACKEND --> SDQ["SD要求キュー / 完了セマフォ"]
    SDQ --> FATFS["FatFs<br/>f_lseek / f_read / f_write / f_sync"]
    FATFS --> DISKIO["sd_spi.c<br/>disk_read / disk_write"]
    DISKIO --> CARD["microSD"]
    BACKEND -->|"log.txt"| LOG["debug_log.c: RAMログ"]
    BACKEND -->|"通信イメージの読み出し"| RDISK["remote_disk.c<br/>ml_remote_read"]
    BACKEND -->|"通信イメージへの書き込み"| REMQ["SDタスク<br/>リモート要求をキューで受け付ける"]
    BACKEND -->|"config.txt"| CFGTXT["storage.c<br/>config_text / apply_config"]
    BACKEND -->|"eraseファイルへの書き込み"| ERASE["storage.c<br/>消去要求を記録 / SDタスクのapply_erase"]
    ERASE -->|"設定のみ"| CFGFILE
    ERASE -->|"全消去"| NUKE["flash_reset.c<br/>RAMで実行 / ROMで消去・USBブート"]
    CFGTXT --> CFGFILE["config_file.c / config_store.c<br/>フラッシュの A / B スロット"]
    ZUSB["usb_descriptors.c: ベンダ IF<br/>zusb_comm.c / zusb_frame.c<br/>ml_zusb_poll"] -->|"要求の組み立て完了"| REMQ
    REMQ --> DISPATCH["remote_disk.c: ml_remote_write（SCSI）<br/>service.c: ml_service_dispatch"]
    DISPATCH -->|"service 0: システム"| SYSTEM["service.c<br/>system_service: CMD_GETINFO・設定コマンド"]
    DISPATCH -->|"service 2: ソケット"| NET["net_worker.c / net-service<br/>net_service.c / net_tls.c / lwIP"]
    NET --> CONTROL["net-closeタスク<br/>close / shutdown"]
    DISPATCH -->|"service 1: リモートドライブ"| DRIVE["remote_service.c<br/>ml_remote_drive_service<br/>要求検査・ユニットの振分け"]
    DRIVE -->|SMB用| REMOTE["network.c: ml_remote_smb_service<br/>remote_sem・接続状態の確認"]
    REMOTE --> SERVICE["x68kserremote/service/remoteserv.c<br/>remote_serv / op_*"]
    DRIVE -->|ツール用| TOOLS["tools_drive.c<br/>MemoLinkZTools / フラッシュ上のX実行ファイル"]
    SERVICE --> ADAPTER["fileop.h<br/>FUNC_*: Human68k 操作を SMB 操作へ変換"]
    ADAPTER --> LIB["libsmb2"]
    LIB --> WIFI["CYW43 / lwIP / Wi-Fi"]
    WIFI --> SERVER["外部 SMB サーバ"]
    ADAPTER -.->|共有名から接続済みコンテキストを検索| CONNECT["smb2connect.c"]
```

USB の READ(10) / WRITE(10) コールバックは 512 バイト単位の `ml_storage_read` / `ml_storage_write` を呼ぶ。`volume.c` は仮想 LBA をメタデータ、実 HDS、通信イメージ（通常ID6・SD未挿入時ID0）に振り分ける。FAT、ディレクトリ、両生成INI は RAM 上で生成し、実カードの FAT セクタを USB へそのまま渡さない。

`volume.c` はファイルのbackend番号を `storage.c` へ渡す。実イメージ・追加INIのI/Oはキュー経由でSDタスクが実行し、
FatFsのdiskioである `sd_spi.c` へ進む。実カードのセクタ番号と仮想FATのLBAは区別する。
書き込み・同期・失敗時の扱いは [仮想FAT](virtual-fat.md#書き込みと障害) に定義する。

通信イメージは `remote_disk.c` が要求を組み立て、サービス層へ渡す。ZUSBは `zusb_frame.c` で断片を組み立て、
`zusb_comm.c` から同じサービス層へ渡す。ZUSB用の要求・応答バッファは `ml_remote_borrow_buffers` で借りる。
service 1のSMB宛てだけが `remoteserv.c` と `fileop.h` を経由してlibsmb2を呼ぶ。
`smb2connect.c` はパスに対応する共有接続を管理する。通信データの形式は [SCSI](scsi-channel-design.md) と [ZUSB](zusb-design.md) を参照。

設定テキストの生成は `config_store.c`、USB書き込みの受付と遅延適用は `storage.c`、
フラッシュ保存は `config_file.c`、保存後の再起動は `storage.c` が担当する。タイミングと排他は [フラッシュ設計](config-flash-design.md#3-反映と排他) を参照。

## タスクと排他

| 処理 | 実行元 | 関連ソース |
| --- | --- | --- |
| USB イベントと MSC 読み書き | `usb_sd` タスク内の `tud_task_ext` | `main.c`、`usb_msc.c`、`storage.c`、`volume.c` |
| BLE MIDI 入力の USB HID 送信 | `usb_sd` タスクのループ（`ml_mimic_poll`） | `mimic_bridge.c`、`usb_descriptors.c` |
| SD のファイル I/O | 専用の `sd` タスク（USB からキュー経由で依頼） | `storage.c`、FatFs、`sd_spi.c` |
| Wi-Fi 接続、SMB 共有の準備、5 分ごとの keepalive と再接続、設定コマンドの Wi-Fi 検索・共有の列挙 | 別の `network` タスク | `network.c`、`smb2connect.c`、libsmb2 |
| ZUSB の要求の受信と応答 | `usb_sd` タスクのループ（`ml_zusb_poll`） | `zusb_comm.c`、`zusb_frame.c`、`usb_descriptors.c` |
| リモートドライブのファイル操作 | SCSIとZUSBともに `sd` タスクで実行 | `remote_disk.c`、`zusb_comm.c`、`network.c`、`remoteserv.c`、`fileop.h`、libsmb2 |
| ソケット処理・DNS・TLS | 専用の `net-service` タスク | `net_worker.c`、`net_service.c`、`net_tls.c`、lwIP |
| close・shutdown | 専用の `net-close` タスク | `net_worker.c`、lwIP |
| マウント変更・設定グループ反映 | `network` タスク（service 0から依頼） | `network.c`、`config_file.c`、libsmb2 |
| 保守ファイルによる消去 | `sd` タスク（`ml_storage_poll`） | `storage.c`、`config_file.c`、`flash_reset.c` |
| `config.txt` の適用（フラッシュ保存と再起動） | `sd` タスク（`ml_storage_poll`） | `storage.c`、`config_file.c`、`config_store.c` |

SMBの接続準備・keepaliveとファイル操作は `remote_sem` で共有状態を保護する。
接続準備中は通常のリモート要求を待たせずbusy応答し、準備後のmutex待ちは最大15秒。
networkタスクは5秒周期でWi-Fiリンクを確認し、5分周期でSMB keepaliveを行う。
USBタスクが受け付けたSCSIとZUSBのリモート要求は、Mimicの設定にかかわらずSDタスクで処理する。処理の完了を待つ間もUSBタスクはUSBイベントを処理し、Mimic有効時はHIDレポートを送信する。
service 2は別キュー・タスクへ渡し、SMB接続ジョブの完了を待たない。
ツールドライブは `remote_sem` と接続状態の確認より前に分岐する。

SD の FatFs・SPI アクセスとカード状態監視は SD タスクが所有する。実 HDS の要求と同期要求はキューで渡し、USB タスクは完了セマフォを待つ。RAM上の仮想FATはSDキューを使わない。SCSI通信イメージへの書き込みもSDキューに渡し、Mimic有効時はMSCコールバックの再試行中にもHIDを処理する。実 HDS の処理中は USB コマンド処理も完了を待つ。

時刻の返却条件は [設定仕様](configuration.md#時刻設定) を参照。ソケットの全解放を予約する条件は [ネットワーク設計](network-service-design.md) を参照。

保守ファイルは `storage.c` が受け付け、SDタスクから設定消去または `flash_reset.c` の全消去を呼ぶ。
実行条件は [初期化ファイル](virtual-fat.md#フラッシュの初期化) を参照。
