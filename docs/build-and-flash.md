# Pico 2 W / Pico W のビルド

このブランチの既定ターゲットは **Pico 2 W（RP2350、Arm Cortex-M33）**。
Pico W（RP2040）も `PICO_BOARD=pico_w` を指定してビルドできる。
Pico SDK 2.2.0、Arm GCC、Ninja、m68k-xelfツールチェーンを使用する。

```sh
git submodule sync
git submodule update --init --recursive
sh build-firmware.sh
```

このコマンドで Pico 2 W 用の `build/memolink.uf2` と Pico W 用の
`build-pico-w/memolink.uf2` を順に生成する。あわせて、git の tag をバージョン番号
(`git describe --tags`。tag がない場合は `unknown`) として、各ビルドディレクトリに
`memolink-<ターゲット>-<バージョン>.uf2` (例: `memolink-pico2_w-20261211.uf2`) の名前で
コピーを作成する。VS Code Pico拡張の Flash Project は
`build/` の Pico 2 W 用を使う。Pico Wだけを個別にビルドする場合は次を実行する。

```sh
cmake -S . -B build-pico-w -G Ninja -DPICO_BOARD=pico_w
cmake --build build-pico-w
```

各ディレクトリに別機種のCMakeキャッシュがある場合は、`cmake --fresh` で設定を作り直す。
両機種に渡すCMakeオプションは `sh build-firmware.sh -D名前=値` の形で指定できる。

ツールチェーンを自動検出できない環境では、次の設定を追加する。

```sh
cmake -S . -B build -G Ninja \
  -DPICO_SDK_PATH="$HOME/.pico-sdk/sdk/2.2.0" \
  -DPICO_TOOLCHAIN_PATH="$HOME/.pico-sdk/toolchain/14_2_Rel1" \
  -DCMAKE_MAKE_PROGRAM="$HOME/.pico-sdk/ninja/v1.12.1/ninja" \
  -DMEMOLINK_M68K_CROSS="$HOME/bin/m68k-xelf/bin/m68k-xelf-"
```

CMakeはツールドライブ用に `tools/zremote.x` と `tools/zinetd/zinetd.x` も自動ビルドし、
フラッシュ内へ組み込む。
ツールドライブから実行するコマンドを更新するには、ファームウェアの再ビルド・書き込みと、
X68000Z側でのコマンドの読み直しが必要。PC上のX実行ファイルをビルドしただけでは実機のツールドライブは変わらない。

成果物は各ビルドディレクトリの `memolink.elf`、`memolink.uf2`、`memolink-<ターゲット>-<バージョン>.uf2`。
バージョンはファームウェアに埋め込まれるビルド識別子と同じ `git describe --tags` の値で、tag が付いたコミットでは tag 名そのものになる。
BOOTSELモードのUSBストレージへ、接続した機種に対応するUF2を書き込む。
通常動作中のめもりんく君の仮想FATは、ファームウェア書き込み先ではない。
SWDではPico 2 Wに `target/rp2350.cfg`、Pico Wに `target/rp2040.cfg` を使用する。

## 機種依存部分

- Pico WはmicroSDとFatFsを組み込まない。仮想FATはID0の通信イメージと設定・ログファイルを公開する。SMBリモートドライブ、ZUSB、zinetdのTCP・UDP・ICMPは利用できる。TLSクライアントはPico 2 Wのみ対応する。
- FreeRTOSはRaspberry Pi公式版の `4f7299d6ea746b27a9dd19e87af568e34bd65b15` を参照する。
  CMakeでRP2350には `RP2350_ARM_NTZ`、RP2040には `RP2040` ポートを選択する。
- RP2350のFPU・割り込み優先度等は `PICO_RP2350` で分岐する。
- 全消去後のROM USBブートは、RP2350では `REBOOT`、RP2040では `RESET_USB_BOOT` を使用する。
  消去開始後は両機種ともRAM・ROM上だけで実行する。
- Pico 2 Wのフラッシュは4 MiB、Pico Wは2 MiB。末尾8 KiBを設定領域、その直前の8 KiBをBLEボンド情報の保存領域とし、ファームウェアはそれより前に収める。
- TinyUSBの `OPT_MCU_RP2040` はSDKのRP2共通USBドライバを選択する名称で、RP2350ビルドでも使用する。

## X68kツールとサンプル

ファームウェアとは別にX実行ファイルだけを作る場合:

```sh
make -C tools CROSS=/path/to/m68k-xelf-
make -C tests CROSS=/path/to/m68k-xelf-
```

前者は `tools/zremote.x` と `tools/zinetd/zinetd.x`、後者はGETINFO確認用の
`tests/x68k_getinfo.x` を生成する。ツールドライブへ反映するには、上記のファームウェアの再ビルド・書き込みが必要。
GETINFOは通信路・サービスの登録状況などを照会する。

## ホストテスト

ファームウェアをビルドしてから実行する。

```sh
FATFS_DIR=build/fatfs tests/run.sh
```

ホストのCコンパイラ、ASan/UBSan、Python 3、ビルド済みツールを使う。
FatFs、`tools_files.inc`、`compile_commands.json` はCMakeのビルドディレクトリから参照する。
別のビルド先では `FATFS_DIR` を変更する。埋め込みツールとコンパイル設定を別の場所から参照する場合は
`TOOLS_ASSET_DIR` も指定する。errnoの整合性検査には、コンパイル設定に記録されたArmコンパイラが必要。

対象は仮想FAT・実FatFs、SCSI/ZUSB、設定スロット・保存失敗の復旧・時刻変換、CLI、
ツールドライブ、zinetd、両機種の全消去ROM呼び出し。
`tests/run_network.sh` で、POSIXソケットとRTOSスタブを使うservice 2のテストも実行する。
ネットワークのテスト範囲は [ネットワーク設計](network-service-design.md#7-検証) を参照。
ホストテストでは実機の書き込み・全消去は行わない。実機で確認済みの項目は [検証済み項目](verified.md) を参照。

## WSL2からのSWD書き込みとUART

Windowsに接続したDebug ProbeはWindows版OpenOCDをWSLから呼び出して使用する。以下はPico 2 W向け。Pico Wでは `target/rp2040.cfg` に変更する。

Pico Debug Probe（CMSIS-DAP v2、`VID_2E8A&PID_000C`）を使う例。SWDでRP2350の両コアを認識できることを確認する:

```sh
OPENOCD_EXE=/home/nakamura/.pico-sdk/openocd/0.12.0+dev/openocd.exe
OPENOCD_SCRIPTS=/home/nakamura/.pico-sdk/openocd/0.12.0+dev/scripts
"$OPENOCD_EXE" -s "$OPENOCD_SCRIPTS" \
  -f interface/cmsis-dap.cfg -f target/rp2350.cfg \
  -c 'adapter speed 5000; init; targets; shutdown'
```

X68000Zを停止し、USBストレージへのアクセスがない状態でELFを書き込む。フラッシュ内容の照合後、Picoをリセットする:

```sh
OPENOCD_EXE=/home/nakamura/.pico-sdk/openocd/0.12.0+dev/openocd.exe
OPENOCD_SCRIPTS=/home/nakamura/.pico-sdk/openocd/0.12.0+dev/scripts
ELF_WIN_PATH="$(wslpath -w "$PWD/build/memolink.elf")"
"$OPENOCD_EXE" -s "$OPENOCD_SCRIPTS" \
  -f interface/cmsis-dap.cfg -f target/rp2350.cfg \
  -c "adapter speed 5000; program {$ELF_WIN_PATH} verify reset exit"
```

`wslpath -w` のUNCパスは例のようにTclの波括弧で囲む。正常終了時は `Programming Finished`、`Verified OK`、`Resetting Target` が表示される。

UART出力の配線は [リファレンス](../Reference.md#配線)、保持ログは [log.txt](virtual-fat.md#logtxt) を参照。
この作業環境ではDebug Probe UARTがCOM4だが、接続環境によって番号は変わる。
PowerShellから読む場合はDTRを有効にする:

```powershell
$port = [System.IO.Ports.SerialPort]::new("COM4", 115200)
$port.DtrEnable = $true
$port.ReadTimeout = 7000
try { $port.Open(); $port.ReadLine() } finally { if ($port.IsOpen) { $port.Close() } }
```

## USB診断ログ

`-DMEMOLINK_USB_TRACE=ON` で起動後のミリ秒（`T=`）、USB初期化・構成、SD初期化と待機を出力する。
MSCの読み書き回数・最終LBA・初回ルートREAD時刻は1秒周期で記録し、セクタごとの出力は避ける。
起動から記録するには、UART収集を開始してからPicoをリセットする。
UART自体の時間的な影響はあるため、通常利用時は同じオプションをOFFに戻してビルドする。

## ネットワーク診断ログ

`cmake -S . -B build -DMEMOLINK_NET_TRACE=ON` で、DNS・ICMPの送受信時刻、TCP connectの開始・完了エラー、
宛先、サイズ、パケットヘッダと、INFOで取得したDNSサーバをUARTへ出力する。
既定はOFF。通常ビルドへ戻すときは同じオプションをOFFにしてビルドする。

## BLE診断ログ

`-DMEMOLINK_BLE_TRACE=ON` で、BLE-MIDIの接続、ATT・SMP、送受信の診断ログを有効にする。既定は `OFF`。通常の出力に戻すには同じオプションを `OFF` に設定して再ビルドする。

ゲームパッドの切り分けには、UARTで `MIDI note`、`Gamepad USB queued`、`Gamepad USB complete` の順に確認する。USBの列挙は `USB configuration descriptor` と `USB HID report descriptor` で、構成・サスペンド・送信可否の変化は `Gamepad USB state` で確認する。

Windows版Mimic-Xが要求するBLEペアリングにはJust Worksで応答する。`MEMOLINK_BLE_TRACE=ON` の場合、ペアリングの完了状態もUARTで確認できる。
