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
