# Halfling68kでゲームを配布する

Halfling68kは、X68000用ゲームを配布（販売を含む）する際に、Human68kの
ライセンスを気にしなくてよい選択肢を提供するための小さなOSです。
Human68kのクローンを目指すものではありません。既存の同人ゲームが
実際に依存しているHuman68k機能の範囲を調べたうえで、ゲームに必要な
機能をおおむね満たすことを目標にしています。

新規に開発するゲームでは、この文書にある「使える機能」の範囲で
開発し、「避けてほしい機能」を使わないことで、Halfling68kを同梱した
起動用ディスクイメージとしてそのまま配布できます。

## ライセンス

Halfling68k本体はMITライセンスです（`LICENSE`参照）。ゲームの
ディスクイメージに `HALFLING.SYS`（OS本体）を同梱して配布・販売
できます。著作権表示とライセンス文の同梱が必要です。

ファイルシステムにはChaN氏のFatFs（R0.15）を使用しています。
FatFsのライセンス表示は `LICENSE` に含まれています。

## 配布用ディスクイメージの作り方

1. ゲームのファイル（`.X`実行ファイル、データ、必要なら常駐
   ドライバ等）を1つのディレクトリに集めます。
2. 起動時に自動実行させたい場合は、そのディレクトリに
   `AUTOEXEC.BAT` を置きます。例えば常駐ドライバを先に実行して
   からゲームを起動する場合は次のように書きます。

   ```
   SYS\ZMSC.X
   GAME.X
   ```

3. `mkxdf.py` で起動用XDFイメージを作成します。

   ```
   ./mkxdf.py ディレクトリ 出力.xdf --label ゲーム名
   ```

   OS本体 `HALFLING.SYS` とブートローダーは自動的に組み込まれます。
   作成したXDFはエミュレータでも、2HDフロッピーディスクに書き込んで
   実機でも起動できます。

対象メディアはX68000標準の2HDフロッピーディスク（1024バイト/
セクタ、FAT12）です。A:が起動ドライブ、B:がもう一方のフロッピー
ドライブになります。ハードディスクや512バイト/セクタの媒体には
対応していません。

## 使える機能

### DOSコール（Fライン例外 `$FFxx`）

Human68k互換のDOSコールのうち、次を実装しています。引数・戻り値の
形式はHuman68kと同じです。旧（v2）番号も受け付けます。

- 文字入出力: `_GETCHAR` `_PUTCHAR` `_INPOUT` `_INKEY` `_GETC`
  `_PRINT` `_KEYSNS` `_KFLUSH` `_GETS` `_CONSNS` `_CINSNS`
  `_COUTSNS` `_PRNSNS` `_FGETC` `_FGETS` `_FPUTC` `_FPUTS`
  `_CONCTRL`
- ファイルI/O: `_OPEN` `_CREATE` `_NEWFILE` `_READ` `_WRITE`
  `_CLOSE` `_SEEK` `_DELETE` `_RENAME` `_CHMOD` `_FILEDATE`
  `_FILES` `_NFILES` `_ALLCLOSE` `_FFLUSH` `_GET_FCB_ADR`
  `_IOCTRL`（一部）
- ディレクトリ・ドライブ: `_MKDIR` `_RMDIR` `_CHDIR` `_CURDIR`
  `_CHGDRV` `_CURDRV` `_DSKFRE` `_NAMECK` `_NAMESTS` `_ASSIGN`
- メモリ: `_MALLOC` `_MFREE` `_SETBLOCK`（MCB形式。子プログラムには
  最大の空きブロックが割り当てられます）
- プロセス: `_EXEC`（モード0〜4、`.X`形式と `.R`形式）、`_EXIT`
  `_EXIT2` `_WAIT` `_KEEPPR`（常駐）、`_GETPDB` `_SETPDB`
- その他: `_SUPER` `_INTVCS` `_INTVCG` `_EXITVC` `_CTRLVC`
  `_ERRVC` `_BUS_ERR` `_GETDATE` `_GETTIME` `_VERNUM`
  （Human68k 3.02形式で返します）`_GETENV` `_BREAKCK`

ファイル名は8.3形式（Shift_JIS可）です。DOSコールに18+3形式の
名前を渡した場合は先頭8+3文字で判定します。ファイルハンドルは
標準デバイス（0〜4）に加えてファイル用に16個まで同時に開けます。

常駐ドライバは、コマンドラインや `AUTOEXEC.BAT` から通常の
プログラムとして実行して常駐させる方式（`_KEEPPR`）に対応して
います。ZMUSICのようにNULデバイスヘッダを走査してデバイスチェーン
に登録するドライバも動作します。

### FEFUNC（Fライン例外 `$FExx`）

FLOAT2.X相当の浮動小数点パッケージを内蔵しているので、FLOAT2.Xを
同梱する必要はありません。次を実装しています。

- 整数乗除算・剰余（`__LMUL` `__LDIV` `__LMOD` `__UMUL` `__UDIV`
  `__UMOD` `__IMUL` `__IDIV`）
- 乱数（`__RANDOMIZE` `__SRAND` `__RAND` `__RND` `__FRND`）
- 文字列⇔整数変換（`__STOL` `__LTOS` `__STOH` `__HTOS` `__STOO`
  `__OTOS` `__STOB` `__BTOS`）
- 文字列⇔double変換（`__VAL` `__USING` `__STOD` `__DTOS`
  `__ECVT` `__FCVT` `__GCVT`）
- int/float/double相互変換、double/floatの比較・四則演算・剰余
- abs/ceil/fix/floor/frac/sgn/sqr/pi（double/float両方）
- 超越関数 sin/cos/tan/atan/log/exp/power/sinh/cosh/tanh/asin/
  acos/log10/log2（double/float両方、級数展開による実装）
- C言語用スタック形式（`$FEE0`〜`$FEFD`）

### シェルとバッチ

起動時に `A:\AUTOEXEC.BAT` があれば自動実行します。`.BAT`ファイル
では `%0`〜`%9` の引数置換、`ECHO ON/OFF`、`REM`、`PAUSE`、行頭の
`@`、4段までのネストに対応しています。シェルのコマンドは
`DIR` `CD` `TYPE` `COPY` `DEL` `REN` `MKDIR` `RMDIR` `FREE`
`MEMFREE` `CLS` `DATE` `VER` `HELP` などです。

## 避けてほしい機能（未対応）

次の機能は実装していません。これらに依存するプログラムは
Halfling68kでは動作しません。新規開発では使わないでください。

- `CONFIG.SYS` の `DEVICE=` による常駐ドライバの組み込み
  （ドライバは `AUTOEXEC.BAT` から実行して常駐させてください。
  `DEVICE=` 経由でしか常駐できないドライバは使えません）
- `PATH` コマンド／PATH検索（プログラムはパス付きで指定して
  ください。環境変数は `PATH=A:\` のみで、`_SETENV` は未実装です）
- `_DUP` / `_FORCE_DUP` による標準入出力の差し替え、NULデバイスの
  オープン
- リダイレクト（`>NUL` など）
- DPBチェーン／デバイスヘッダ連結を前提とする常駐プログラム
  （LZDSYSのような圧縮ファイルシステム等）
- ハードディスク、512バイト/セクタ媒体、ロングファイルネーム
- 上記以外の未実装DOSコール・FEFUNC（呼び出すとエラーが返り、
  画面に未実装の旨が表示されます）

また、確保したメモリバッファの範囲を超えて書き込むなど、OS側の
配置に偶然依存する書き方は避けてください。Human68kとメモリ配置が
異なるため、Human68kで動いていてもHalfling68kで壊れる場合が
あります。
