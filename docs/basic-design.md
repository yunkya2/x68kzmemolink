# MemoLink 基本設計

本書は現在の実装の全体構成を示す。利用方法はリポジトリ直下の [README](../README.md)、検証済みの項目は [検証済み項目](verified.md) を参照。

## 対象と境界

Pico 2 W / Pico Wに接続したmicroSD上の既存イメージと、Wi-Fi/SMBのリモートドライブを、一つのUSB接続からX68000Zへ提供する。既定ターゲットはPico 2 W（RP2350 Arm）で、Pico W（RP2040）もビルド時に選択できる。

USB MSCのLUNは1つであり、エミュレータがINIから割り当てるSCSI ID、Human68kのドライブ文字、サービス内のユニット番号とは別の階層である。

| 構成要素 | 担当ソース | 詳細仕様 |
| --- | --- | --- |
| USB MSC、仮想FAT、SD実ファイル | usb_msc.c、volume.c、storage.c、sd_spi.c | [公開名・INI・書き込み](virtual-fat.md) |
| 通信イメージ、ブートローダとドライバの提供 | remote_disk.c、driver/ | [SCSI通信路](scsi-channel-design.md) |
| BLE MIDI → USB HID | mimic_bridge.c、usb_descriptors.c | [USB構成・入力割り当て](zusb-design.md#2-usb-デバイス構成本プロジェクト) |
| X68000Z専用キーボードモード | `src/usb_descriptors.c`、`src/mimic_bridge.c` | [専用キーボードモード](mimic-keyboard-mode-design.md) |
| Mimic bridgeの有効無効設定 | `src/main.c`、`src/usb_descriptors.c` | [有効無効設定](mimic-bridge-config-design.md) |
| ZUSB輸送層 | zusb_comm.c、zusb_frame.c、transport/zusbcomm.c | [ZUSB通信路](zusb-design.md) |
| service 0（システム・設定） | service.c、config_file.c、config_store.c | [設定APIと保存形式](config-flash-design.md) |
| service 1（SMB・読み取り専用ツール） | remote_service.c、network.c、tools_drive.c | [ツールドライブ](tools-drive-design.md) |
| service 2（IPv4ソケット） | net_worker.c、net_service.c | [ネットワークサービス](network-service-design.md) |

## ストレージと通信の分離

仮想FATは元カードのINIを固定名の割り当てへ変換する。実カードのFATはFatFsだけが管理し、ホストへ直接公開しない。同じ実ファイルへの参照はSDハンドルを共有するが、仮想クラスタチェーンは別に割り当てる。FATセクタは要求時に生成し、全テーブルをRAMへ置かない。

通信イメージのデータから読み込まれる常駐ドライバが、service 0/1/2の窓口を提供する。ドライバは起動時にZUSBを優先し、使えなければSCSI通信路を選ぶ。サービスの要求形式は両輸送層で共通。GETINFOのサービスビットマップはハンドラの登録を示し、ネットワーク接続完了とは区別する。

ツールドライブはservice 1がフラッシュ内の実行ファイルを直接返す。配布用FATイメージやUSB LUNを追加せず、Wi-Fi・SMB未設定でも利用できる。

## タスクと待機

USB、SD、Wi-Fi/SMB接続、ソケット操作、切断制御を別タスクで実行する。USBはSD・ネットワークの初期化を待たず開始し、カード非依存のブートセクタ・固定ルート・ログを返す。カード構成に依存する読み出しはSD初期化完了を待つ。

USBタスクはSCSIとZUSBのリモート要求をSDタスクへ渡し、完了までUSBイベントを処理する。Mimic有効時はこの間もHIDを送信する。microSD上の実ファイルI/Oでは、USBタスクは処理の完了を待つ。タスクごとの所有権・キュー・セマフォと図は [I/O経路](server-source-flow.md) に集約する。

## 設定と障害

接続・時刻・台数・ツール設定はフラッシュへ保存する。PCではconfig.txt、X68000Zではservice 0を使う。保存済み設定と動作中設定を分け、グループ単位で即時反映する。台数に関係する変更は起動時に適用する。

設定項目・既定値・時刻変換は [接続設定](configuration.md)、CLIの操作と再起動条件は [zremotecli](zremotecli.md)、保存時の排他と復旧は [フラッシュ設計](config-flash-design.md) を参照。

仮想構成は起動中固定し、ホストの管理領域書き込みは構成変更に使わない。実データの処理失敗はホストへ返す。SD抜去・I/O失敗からの自動復帰は行わず、microSDまたはPicoの再接続後はX68000 Zの再起動を必要とする。詳細は [仮想FAT](virtual-fat.md#書き込みと障害) に定義する。
