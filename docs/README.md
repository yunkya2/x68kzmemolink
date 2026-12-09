# ドキュメント案内

文書は利用方法と現在の実装仕様に分けて管理する。

| 種類 | 置き場所 | 内容 |
| --- | --- | --- |
| 利用方法 | リポジトリ直下の [README](../README.md)、[クイックスタート](../QUICKSTART.md)、[リファレンス](../Reference.md) | 利用者向け。READMEが概要、クイックスタートが導入手順、リファレンスが機能とコマンドの詳細。ビルド手順以外は、ここにある実装仕様の文書を参照しない |
| 現在の実装仕様 | このディレクトリ | コードの内部仕様と検証済み項目。今後の機能追加時に参照する |

## 現在の実装仕様

| 文書 | 記載する内容 |
| --- | --- |
| [基本設計](basic-design.md) | 機能の境界、構成要素、詳細仕様への入口 |
| [仮想FAT](virtual-fat.md) | 公開名、INI変換、容量・入力制限、書き込み、ログ、消去用ファイル |
| [ソースとI/O経路](server-source-flow.md) | 起動・USB・SD・SMB・ソケットの図、タスクと排他 |
| [Pico側の関数一覧](server-function-reference.md) | ソースごとの関数索引 |
| [SCSI通信路](scsi-channel-design.md) | 通信ヘッダ、ページ転送、共通サービスAPI、通信イメージのセクタ配置 |
| [ZUSB通信路](zusb-design.md) | USB記述子、輸送層の選択、フレーム、再接続と制限 |
| [通信部の共用と直接接続](standalone-transport-design.md) | ZREMOTE・zremote・zinetdで共通のZUSB/SCSI通信部、ドライブ0台時の動作 |
| [X68000Z専用キーボードモード](mimic-keyboard-mode-design.md) | 専用キーボードのVID/PIDを名乗るモード、LED制御、ZUSBへの影響 |
| [Mimic bridgeの有効無効設定](mimic-bridge-config-design.md) | BLE・ゲームパッドをflash設定で切り替える |
| [接続設定](configuration.md) | config.txtの書式、全項目、既定値、パスワード、時刻変換 |
| [フラッシュ設定・service 0 API](config-flash-design.md) | 保存形式、設定API、保存と反映の排他 |
| [設定操作ごとの保存の動作](config-operations.md) | CUI・GUIの操作ごとのフラッシュ保存と反映 |
| [zremote.x](zremotecli.md) | コマンド、表示、即時反映と再起動条件 |
| [GUIの接続状態と画面更新](gui-connection-state-design.md) | 接続段階の状態と画面の対応 |
| [ツールドライブ](tools-drive-design.md) | ドライブ配置、読み取り専用サービスの実装 |
| [ネットワークサービス](network-service-design.md) | service 2、ソケット資源、zinetdのAPI対応、DNS・接続・解放 |
| [zinetd.x](zinetd.md) | 常駐・解除、利用条件、由来 |
| [識別文字列一覧](identifiers.md) | USB記述子、デバイス名、ラベル、バージョン表示など、バイナリに埋め込む識別文字列 |

## 開発・検証

| 文書 | 記載する内容 |
| --- | --- |
| [ビルド・書き込み・テスト](build-and-flash.md) | 機種選択、依存の取得、ビルド、実機書き込み、UART・診断、テスト実行 |
| [検証済み項目](verified.md) | ホストテストの範囲と、実機で確認できた操作 |

## 保守のルール

- 実装を変更したら、該当する仕様文書を実装に合わせて更新する。
- 利用者に見える動作が変わるときは、[README](../README.md)・[クイックスタート](../QUICKSTART.md)・[リファレンス](../Reference.md) のうち該当するものも更新する。
- この文書群には、実装済み・検証済みの内容だけを書く。
