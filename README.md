# Halfling68k — Human68kなしで起動する小さなOS (X68000)

X68000でHuman68kを介さずにフロッピーから直接起動する、Human68k互換
DOSコールを持つ小さなOS。FATファイルシステムのファイル操作を行う
シェルと、.Xプログラムの実行 (DOS `_EXEC`) ができる。
名前はHuman68kのもじりで、「人間より小さくて質素な種族」から。

## 仕組み

- **ブートセクタ** (`boot/boot.s`): IPL ROMが $2000 に読み込んで実行する。
  OS本体は通常ファイル `HALFLING.SYS` としてFATに置かれており、
  ブートコードがBPBからルートディレクトリ位置を求めて読み込み、
  エントリを検索し、先頭クラスタからファイル長の分だけ
  (連続領域に配置されている前提、HUMAN.SYSと同じ方式)
  IOCS `_B_READ` で $6800 にロードしてジャンプする。
- **OS本体** (`src/`): Human68kのDOSコールは使わないが、文字
  入出力もファイルI/Oも、Human68kと同じFライン例外によるDOSコール
  の仕組みを自前で実装して経由している。Fライン入口
  (`src/doscall.s`) が機能番号と引数ポインタを取り出してCの
  ディスパッチャ (`src/dos.c`) を呼び、文字入出力はIOCS ROM
  サービス、ファイルI/Oはフリーの
  [FatFs](https://elm-chan.org/fsw/ff/) R0.15 (ChaN氏) で処理する。
  シェル側のクライアントAPIは `src/dos.h` (`_dos_open` 等)。
  引数はスタック渡し、結果はD0 (負値はHuman68k式エラーコード)、
  他レジスタ保持というHuman68kと同じ契約。ファイルハンドルは
  0〜4が標準デバイス、5〜20がファイル (同時に16個まで)。
- 実装済みDOSコール:
  - 文字入出力: `_GETCHAR` ($FF01) / `_PUTCHAR` ($FF02) /
    `_INPOUT` ($FF06) / `_INKEY` ($FF07) / `_GETC` ($FF08) /
    `_PRINT` ($FF09) / `_KEYSNS` ($FF0B) / `_KFLUSH` ($FF0C) /
    `_CONCTRL` ($FF23)
  - ファイルI/O: `_MKDIR` ($FF39) / `_RMDIR` ($FF3A) /
    `_CHDIR` ($FF3B) / `_CREATE` ($FF3C) / `_OPEN` ($FF3D) /
    `_CLOSE` ($FF3E) / `_READ` ($FF3F) / `_WRITE` ($FF40) /
    `_DELETE` ($FF41) / `_SEEK` ($FF42) / `_CHMOD` ($FF43) /
    `_CURDIR` ($FF47) / `_FILES` ($FF4E) / `_NFILES` ($FF4F) /
    `_RENAME` ($FF86) / `_FILEDATE` ($FF87) / `_NEWFILE` ($FF8B) /
    `_NAMECK` ($FF37)。ファイル名はHuman68kと同じ18+3形式で、
    判定は先頭8+3文字のみ (DOSコール層で各パス要素を8+3に
    切り詰めてからFatFsに渡す)
  - ドライブ/その他: `_FFLUSH` ($FF0D) / `_CHGDRV` ($FF0E) /
    `_CURDRV` ($FF19) / `_GETDATE` ($FF2A) / `_GETTIME` ($FF2C) /
    `_VERNUM` ($FF30) / `_DSKFRE` ($FF36) / `_EXIT` ($FF00) /
    `_EXIT2` ($FF4C) / `_WAIT` ($FF4D) / `_GETS` ($FF0A) /
    `_FGETC` ($FF1B) / `_FGETS` ($FF1C) / `_FPUTC` ($FF1D) /
    `_FPUTS` ($FF1E) / `_ALLCLOSE` ($FF1F) / `_IOCTRL` ($FF44,
    モード0/1のみ)
  - メモリ/実行: `_MALLOC` ($FF48) / `_MFREE` ($FF49) /
    `_SETBLOCK` ($FF4A) / `_EXEC` ($FF4B) / `_SUPER` ($FF20) /
    `_INTVCS` ($FF25) / `_INTVCG` ($FF35) / `_SETPDB` ($FF80) /
    `_GETPDB` ($FF81) / `_GETENV` ($FF83) / `_KEEPPR` ($FF31) /
    `_BUS_ERR` ($FFF7) / `_EXITVC` ($FFF0) / `_CTRLVC` ($FFF1) /
    `_ERRVC` ($FFF2)。$FF50〜$FF7Fにあったv2番号のコール
    (`_SETPDB` $FF50、`_GETPDB` $FF51、`_SETENV` $FF52、
    `_GETENV` $FF53、`_RENAME` $FF56、`_FILEDATE` $FF57、
    `_NEWFILE` $FF5B) も受け付ける (`_SETENV` は未実装で
    エラーを返す)
  - `_EXEC` はモード0 (ロードして実行) / 1 (ロードのみ、MCB
    アドレスを返す) / 2 (パス検索) / 3 (指定アドレスへロード) /
    4 (ロード済みプログラムを実行) に対応。.X形式 (HUヘッダ) を
    読み、再配置して、MCB+16にPSP、MCB+256にプログラムを配置し、
    A0=MCB、A1=プログラム終端、A2=コマンドライン、A3=環境変数で
    ユーザーモード起動する。子プログラムの `_EXIT`/`_EXIT2` で
    シェルに復帰し、終了コードが `_EXEC` の戻り値になる。
    終了時に子のメモリブロック・ファイルハンドル・割り込み
    ベクタは自動で後始末される (`_KEEPPR` で常駐した場合は
    ブロックとベクタを残す)。メモリ管理は、起動直後に確保する
    シェル用64KiBブロック (スタックはその末尾) から、SRAMの
    $ED0008に設定された実装メモリ終端までを16バイトのMCB付き
    ブロックで管理する。子プロセスはシェルブロックの後ろの
    空きメモリを使う。シェルはユーザーモードで動き、DOSコール
    発行時にFライン例外でスーパーバイザーモードへ移行する。
    OSのスーパーバイザスタックはOS本体のロードアドレス$6800
    からアドレスの若い方へ伸び、別ブロックを確保しているのは
    ユーザースタック側 (シェルブロック末尾がシェルのUSPで、
    子プロセスの初期USPとしても渡す) である。子プロセスの
    スーパーバイザスタックは親が_EXECを実行した際のSSPを
    そのまま使い続ける (execの復帰コンテキスト分だけ下げる)。
  - `_FILES` の検索属性にボリュームラベル ($08) を含めると
    ラベルだけが返る。`_CURDIR` はHuman68k形式 (ドライブ名なし、
    先頭の `\` なし、ルートは空文字列)。
  - MOUNTはHuman68kにDOSコール相当物がないため、Fラインでは
    なく通常のC関数 (`dos_remount`) としてシェルから呼んでいる。
    カーソル位置決め (`_B_LOCATE`) もDOS側に相当物がないため
    IOCS直接。
  - FEFUNC ($FExx、FLOAT2.X相当) も自前で提供する: 整数
    乗除算・剰余、rand/srand/randomize/rnd、文字列⇔整数変換
    (`__STOO` 等)、int/float/double変換、doubleの比較・四則
    演算。未実装の番号は-1を返しCフラグを立てる。
  - `_CONCTRL` のモード14はスクロール範囲のみ切り替える。
    ファンクションキー行の文字表示は行わない。
- ディスクは通常のFAT12ボリューム (2HD, 1024バイト/セクタ、
  予約セクタ1) で、Human68kやPCからもデータディスクとして
  読み書きできる。`HALFLING.SYS` を差し替えればOSを更新
  できるが、連続領域に配置されている必要がある
  (断片化するとブート時に正しくロードできない)。

FatFsへの変更点 (`fatfs/ff.c`):

1. `check_fs()` がブートセクタ先頭バイトとしてx86のジャンプ命令
   (0xEB/0xE9/0xE8) しか認めないため、X68000のBRA.S (0x60) も
   受け付けるようにした。
2. 非LFN構成の `create_name()` で、次セグメント先頭バイトの終端判定が
   符号付き `char` 比較になっており、SJISリードバイト (0x80以上) で
   始まる名前がサブディレクトリ配下にあると「最後のセグメント」と
   誤判定される問題を `(BYTE)` キャストで修正した
   (例: `COPY *.TXT TXTBAK` で `TXTBAK/テスト.TXT` の作成が失敗していた)。
3. 初期Human68k形式ディスク (BPBがオフセット18にビッグエンディアンで
   置かれたもの) をマウントできるよう、メモリ上でのみDOS形式BPBへ
   変換する `x68k_bpb_translate()` を追加した。
4. SFNディレクトリエントリに小文字が含まれる場合 (例: `GRADIUS.68k`)
   にも開けるよう、名前照合を大文字小文字区別なしにした。

## 使い方

`halfling68k.xdf` をFD0に入れて起動する (実機ではOPT.1+RESET等でFD起動)。
A: が起動ディスク、B: がもう一方のフロッピー。

| コマンド | 説明 |
|---|---|
| `DIR [path]` / `LS` | ディレクトリ表示 (ワイルドカード可) |
| `CD [path]` | カレントディレクトリ変更/表示 |
| `A:` / `B:` | ドライブ切替 |
| `TYPE file` | ファイル内容表示 (30行ごとに --More--) |
| `COPY src dst` | コピー (ワイルドカード可、dstはディレクトリ可) |
| `DEL file` | 削除 (ワイルドカード可) |
| `REN old new` | 名前変更 |
| `MKDIR dir` / `RMDIR dir` | ディレクトリ作成/削除 |
| `FREE [drive]` | 空き容量表示 |
| `MEMFREE` | 空きメモリ量表示 |
| `MOUNT [drive]` | 再マウント (ディスク交換後) |
| `RUN file [args]` | .Xプログラム実行 (DOS `_EXEC`)。未知のコマンドも `.X` として実行を試みる |
| `CLS` / `DATE` / `VER` / `HELP` | その他 |

サンプルとして `HELLO.X` (ソースは `sample/hello.c`) が入っている。
`RUN HELLO.X world` または `HELLO world` で実行できる。

起動時に `A:\AUTOEXEC.BAT` があれば各行をシェルコマンドとして実行する。

パス区切りは `\` と `/` の両方が使える。ファイル名は18+3形式
(Shift_JIS) で、判定は先頭8+3文字のみ。

## 制約

- 対象は2HD (1024バイト/セクタ) のFAT12のみ。512バイト/セクタの
  ディスク (2DD/1.44MB) やHDDには未対応。
- ロングファイル名 (LFN) 未対応。PCで作ったLFN付きディスクでは
  8.3の別名で表示される。
- ディスクを交換したら `MOUNT` (B:への切替時は自動で再マウント)。
- 終了コマンドはない。RESETでIPLに戻る。

## ビルド

elf2x68kツールチェイン (`~/workspace/x68k-dev/elf2x68k`) を使用。

```
make            # halfling68k.xdf と sys/halfling.bin を生成
make clean
```

任意のディレクトリを起動可能なXDFにするには次を実行する。
`sys/halfling.bin` がイメージ内の `HALFLING.SYS` になり、
ディレクトリ内の他のファイルもイメージに入る (元のディレクトリは変更しない)。

```
python3 mkxdf.py ディレクトリ 出力.xdf [--label ボリュームラベル]
```

必要なら `--shell` と `--boot` で使用するバイナリを指定できる。

## リリースアーカイブ

```
make release    # release/halfling68k-<version>.zip / .tar.gz
```

アーカイブにはビルド済みの `sys/halfling.bin` (OS本体)、
`sys/boot.bin` (ブートローダー)、`mkxdf.py`、README、LICENSE、
サンプルが入る。利用者は展開して、自分のファイルを入れた
ディレクトリを `mkxdf.py` に渡すだけで起動用XDFを作れる
(Python 3のみ必要、ツールチェイン不要)。
8.3形式を超えるファイル名は各部分を8バイト・3バイトで切り捨てる。
ファイルの内容は変更しない。同じ短縮名になるファイルがある場合は
エラーにする。

リンクはelf2x68kのHuman68kなし用specsを使う
(elf2x68k-sampleのhellosysと同じ方式):

```
m68k-xelf-gcc -nostdlib -nostartfiles -specs=x68knodos.specs -Ttext=0x6800 ...
```

配置アドレスは `-Ttext` で指定する。自前の `-T` リンカスクリプトは
使えない: specsが `-dT x68k.ld` を追加し、そちらが優先されて
ベース0でリンクされてしまう (Makefileに `_start` アドレスの検査入り)。
crt0は自前のものを使うため `-nostartfiles` (起動ドライブのpda_modeを
D7から受け取る必要があるため)。BSSクリア範囲はx68k.ldの
`__bss_start`〜`_end`。ブートセクタはx68k.ldが付けるinit/finiスタブ分
(16バイト) を切り落として1024バイトにしている。

## 検証

ヘッドレスix68k (MCP経由) で起動とコマンド実行を確認している。
音声・実機・WebX68kでの動作は未確認。

## ライセンス

自作コードはMITライセンス (`LICENSE` 参照)。`fatfs/` 以下のFatFsは
ChaN氏の著作物で、そちらのライセンス条件に従う
(`fatfs/ff.h` 冒頭と `fatfs/00readme.txt` 参照)。
