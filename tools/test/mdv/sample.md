# 見出し H1 と `code` & *斜体*

日本語の段落で、**太字**と*斜体*と~~取り消し~~と`code`があります。ここは長い文なので折り返されるはずです。リンクは[手引き](docs/a.md#top)、URL は https://example.com/ です。
改行の次の行。英語 word
next line.

## 一覧

- 一つ目
  - 入れ子
    1. 番号
    2. 番号二
  - もう一つ
- 二つ目の長い項目は折り返したときに頭がそろうはずです。二つ目の長い項目は折り返したときに頭がそろうはずです。二つ目の長い項目は
- [ ] まだ
- [x] 済み

1. ゆるい一覧

   続きの段落
2. 次

> 引用です。
> - 中の一覧
>
> > 二重の引用

### 三つ目

```c
int main(void)
{
	printf("hello\n");   // とても長い行 aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa
}
```

| 名前 | 説明 | 数 |
|---|:---:|--:|
| `ls` | ファイルの一覧を出す | 1 |
| `long-command` | とても長い説明がここに入るので、ますの中で折り返すはずです。とても長い説明がここに入る | 12345 |

<!-- comment -->
<p align="center"><img src="g.png" alt="図"> text &amp; more<br>next</p>

![ない画像](none.png) &copy; &nbsp; &#x3042;

![](g.png)

終わり

| コードの中の縦線 | 右 |
|---|--:|
| `a \| b` | 1<br>22 |

[行き先](#一覧)のあるリンクと、`制御文字` ` ` &#27;[31m は出さない。

#### 四つ目

##### 五つ目

###### 六つ目

```mermaid
pie showData
    title 飼っている動物
    "犬" : 386
    "猫" : 185.9
    "うさぎ" : 60
    "Rats" : 15
    "小鳥" : 90
```

```mermaid
xychart-beta
    title "売り上げ"
    x-axis [1月, 2月, 3月, 4月, 5月, 6月, 7月, 8月]
    y-axis "万円" 0 --> 11000
    bar [5000, 6000, 7500, 8200, 9500, 10500, 11000, 10200]
    line [5000, 6000, 7500, 8200, 9500, 10500, 11000, 10200]
```

```mermaid
xychart-beta
    title "温度"
    x-axis "時刻" 0 --> 24
    y-axis "℃"
    line "室内" [21.5, 21, 20.8, 22, 24.5, 26, 25, 23, 22]
    line "外" [12, 11, 10.5, 14, 19, 22, 18, 14, 12.5]
```

```mermaid
xychart
    x-axis ["Raspberry Pi 5", "Raspberry Pi Zero 2 W", "Another long name here", D, E, F, G]
    bar "前" [100, 40, 33, 5, 80, 77, 12]
    bar "後" [120, 45, 60, 7, 90, 70, 30]
```

```mermaid
graph TD
  A --> B
```
