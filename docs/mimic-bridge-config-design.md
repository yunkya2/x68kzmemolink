# Mimic bridgeの有効無効設定の設計

状態: 実装済み。
関連: [X68000Z専用キーボードモード](mimic-keyboard-mode-design.md)、[USB構成](zusb-design.md#2-usb-デバイス構成本プロジェクト)、[設定API](config-flash-design.md)、[設定の反映](config-operations.md)。

## 1. 目的

BLE MIDI → USB HIDのMimic bridge（`src/mimic_bridge.c`）では、次の2点をflash設定で選べる。

1. Mimic bridge（BLE）を使うか使わないか。
2. 使う場合に、ゲームパッド（joypad）を使うかどうか。

キーボードとマウスは複数のMimicを同時に接続してもX68000側で1つの入力として合成できる。ゲームパッドはMimicを複数つなぐとX68000側で別のコントローラとして扱われるため、1台だけにゲームパッドを使わせたい場合に切り離せるようにする。

## 2. 設定項目

| config.txt | 項目ID | 値 | 既定値 |
| --- | --- | --- | --- |
| MIMIC | `VD_CFG_MIMIC` = 12 | `1`=有効、`0`=無効 | 無効（空欄・未設定も無効） |
| MIMICPAD | `VD_CFG_MIMICPAD` = 13 | `1`=ゲームパッドを使う、`0`=使わない | 使わない（空欄・未設定も使わない） |
| MIMICNAME | `VD_CFG_MIMICNAME` = 15 | BLEの機器名。ASCII表示文字（0x20〜0x7e）で最大29文字 | `MemoLinkZ`（空欄も `MemoLinkZ`） |

- `MIMIC=0` のときはゲームパッドも無効になる。GUIと `zremote stat` には `MIMICPAD` と `USBID` を表示しない（生成する `config.txt` には常に表示する）。
- `MIMICNAME` はBLEのローカル名（スキャンレスポンス）とGAP Device Nameの両方に使う。起動時に1回だけ読むため、変更は再起動後に反映される。レガシー広告のスキャンレスポンスが31バイトのため、29文字までに制限する。設定には `MIMIC` の状態を問わない。設定GUIでは `MIMIC=1` のときだけ表示し、CLIは `zremote config -n 名前`（空文字で既定値）で設定する。`zremote stat` も `MIMIC=1` のときだけ表示する。GUIで半角英数字記号以外を入力するとPicoが拒否し、保存失敗として元の値に戻る。
- 保存形式、検証（空・`0`・`1` 以外はエラー）、`config.txt` 出力、service 0 のGET/SETは `TOOLSDRIVE` / `TIMESYNC` と同じ作りにする（`struct ml_config` に `mimic[2]`、`mimic_pad[2]` を追加し、`g_fixed_items[]` に登録する）。
- 項目IDは [config-flash-design.md](config-flash-design.md) の項目ID表にある。`REMOTE0～` の16〜22とは重ならない。
- 設定GUIの詳細設定で `MIMIC` / `MIMICPAD` を選ぶか、CLIで `zremote config -m 0` / `zremote config -p 0` を実行する。`1` を指定すると再び有効になる。

## 3. 動作

反映は次回起動時（`TOOLSDRIVE` と同じ「保存のみ・要再起動」）。USBデスクリプタをTinyUSB初期化前に決めるため、実行中の切り替えは行わない。

| 設定 | BLE | USB HID IF | IDENTIFY応答のチャネル |
| --- | --- | --- | --- |
| `MIMIC=0` | BLE接続を開始しない（`ml_mimic_init()` を呼ばない） | キーボード・マウス・ゲームパッドを出さない | ― |
| `MIMIC=1`、`MIMICPAD=1` | 接続する | キーボード・マウス・ゲームパッド | キーボード・マウス・ゲームパッド |
| `MIMIC=1`、`MIMICPAD=0` | 接続する | キーボード・マウス（ゲームパッドIFを出さない） | キーボード・マウスのみ（ゲームパッドを広告しないので、アプリ側にジョイスティックが出ない） |

- `ml_mimic_init()` と `ml_mimic_poll()` は、設定を `main.c` で読んで呼び分ける。無効時の `ml_mimic_poll()` 呼び出しも省く。
- `MIMICPAD=0` のときは、ゲームパッドチャネルのMIDIノートを念のため無視する（アプリが古い広告情報を持っていた場合の保険）。
- `tud_hid_set_report_cb()` などのHID処理は、IFが存在しないときは呼ばれない。

## 4. USBデスクリプタ

設定により構成記述子のインターフェース数が変わる。

| 構成 | インターフェース |
| --- | --- |
| `MIMIC=1`、`MIMICPAD=1` | #0 MSC、#1 ベンダ、#2 キーボード、#3 拡張HID、#4 マウス、#5 ゲームパッド |
| `MIMICPAD=0` | #0 MSC、#1 ベンダ、#2 キーボード、#3 拡張HID、#4 マウス |
| `MIMIC=0` | #0 MSC、#1 ベンダ |

- MSCとベンダのインターフェース番号は全構成で #0、#1。X68kドライバはベンダクラスのインターフェースを探す。
- 構成記述子は `tud_descriptor_configuration_cb()` で、設定に合う静的配列を返す。`TUD_CONFIG_DESCRIPTOR` の `wTotalLength` とインターフェース数を合わせる。
- `CFG_TUD_HID` の数はコンパイル時に決まるため、使わないIFのHIDインスタンスはTinyUSB上は確保したままとし、記述子に出さないことで対応する。
- Mimic有効時は `USBID` で選んだVID/PIDを使う。無効時は標準VID/PIDで列挙し、保存済みの `USBID` は再有効化まで保持する。構成ごとに `bcdDevice` を変える。全機能は `0x0302`、ゲームパッド無効時は `0x0303`、Mimic無効時は `0x0304`。
- キーボードモード間の共通構成は[専用キーボードモード](mimic-keyboard-mode-design.md)の3節を参照。
