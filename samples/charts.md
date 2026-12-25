# mdv のグラフの見本

`mdv /usr/share/samples/charts.md` で見る。書き方は Mermaid と同じなので、GitHub でもグラフになる。

## 円グラフ

```mermaid
pie showData
    title 飼っている動物
    "犬" : 386
    "猫" : 185.9
    "うさぎ" : 60
    "ハムスター" : 15
    "小鳥" : 90
```

## 棒グラフと折れ線

```mermaid
xychart-beta
    title "売り上げ"
    x-axis [1月, 2月, 3月, 4月, 5月, 6月, 7月, 8月]
    y-axis "万円" 0 --> 11000
    bar [5000, 6000, 7500, 8200, 9500, 10500, 11000, 10200]
    line [5000, 6000, 7500, 8200, 9500, 10500, 11000, 10200]
```

## 折れ線を 2 本

```mermaid
xychart-beta
    title "温度"
    x-axis "時刻" 0 --> 24
    y-axis "度"
    line "室内" [21.5, 21, 20.8, 22, 24.5, 26, 25, 23, 22]
    line "外" [12, 11, 10.5, 14, 19, 22, 18, 14, 12.5]
```

## 横向き

```mermaid
xychart-beta horizontal
    title "好きな果物"
    x-axis ["りんご", "みかん", "ぶどう", "もも"]
    bar [12, 18, 7, 15]
```

## プログラムの結果をグラフにする

計算した結果を、上の書き方（` ```mermaid ` から ` ``` ` まで）で `printf` で書き出し、`mdv` に渡すと、そのままグラフで見られる。

```
./myprog | mdv
```

例: [chart.c](chart.c)（素数の数を数えて、折れ線と円グラフにする）

```
run /usr/share/samples/chart.c | mdv
```
