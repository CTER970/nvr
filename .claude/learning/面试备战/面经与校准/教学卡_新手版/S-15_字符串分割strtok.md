# S-15｜手写字符串分割 strtok

> **卡头**：S-15｜strtok 手写｜F2 库函数手写族｜批 B3｜Easy｜纯 C
> **实证**：CVTE HS-014（原题）
> **定位**：协议拆包/命令行分词的日常件；strtok 两个坑——static 内部指针 + 破坏原串——是嵌入式高频冷知识。

## 一、题目解析

- **输入**：待分割串 `s`、分隔符集合 `delim`（如 " ," = 空格或逗号都算）。
- **输出**：逐次调用返回下一个 token 的指针；分完返回 `NULL`。
- **约束确认**：
  1. 连续分隔符？→ 折叠成一个，不返回空 token。
  2. 原串还能原样用吗？→ **不能**，分隔符被就地改成 '\0'。
  3. 怎么表示"接着上次继续"？→ 后续调用第一个参数传 `NULL`。
- **一句话考什么**：游标推进 + 就地终止的解析手法，外加对 strtok 副作用的清醒认知。

## 二、解题思路

每拍两个动作：①跳过分隔符（游标推到非分隔符或串尾）；②从当前点扫到下一个分隔符，**把它写成 '\0'**，返回段头，游标停在改写字+1 处下次继续。

"下次从哪继续"这个状态不能放在调用者栈上（那就是 strtok_r 了）——strtok 把它藏在函数内部 static 变量里：

```
s = "ip:192.168.1.5",  delim = ":."
第1次传串: 无前置分隔 → 扫到 ':' 改成 '\0' → 返回 "ip"
           串变成 "ip\0192.168.1.5"，static 游标停在 '1'
第2次传NULL: 从游标扫到 '.' → 返回 "192"
第3/4次: "168" / "1"
第5次: 游标到 '\0' → 返回 NULL
```

static 游标就是"隐身状态"——它同时解释了两个坑：非重入（信号处理函数里调用是灾难）、同一时刻只能拆一条串。

**不变量**：每次返回时 static 游标恒指向"下一个未消费字符"或 NULL，token 之间不重不漏。

## 三、代码

### 面试清爽版

```c
#include <string.h>

char *my_strtok(char *s, const char *delim)
{
    static char *save = NULL;
    if (s) save = s;
    if (!save) return NULL;

    char *p = save;
    while (*p && strchr(delim, *p)) p++;
    if (!*p) { save = NULL; return NULL; }

    char *tok = p;
    while (*p && !strchr(delim, *p)) p++;

    if (*p) { *p = '\0'; save = p + 1; }
    else save = NULL;
    return tok;
}
```

### 新手教学版

```c
#include <string.h>

char *my_strtok(char *s, const char *delim)
{
    // static 保存跨调用游标：代价是不可重入、同一时刻只能拆一条串
    static char *save = NULL;

    if (s) save = s;            // 首调传串；之后传 NULL = "接着上次"——这是新旧串的分岔点
    if (!save) return NULL;      // 一上来就传 NULL：无状态可续

    char *p = save;
    while (*p && strchr(delim, *p)) p++;   // 阶段一：跳前导分隔符，连续分隔符在此折叠
    if (!*p) { save = NULL; return NULL; } // 整串都是分隔符 / 已到尾

    char *tok = p;
    while (*p && !strchr(delim, *p)) p++;  // 阶段二：token 扫到下一个分隔符或串尾

    if (*p) { *p = '\0'; save = p + 1; }   // 坑二现场：就地把分隔符改 '\0'——原串从此被破坏
    else save = NULL;                       // 到尾：下次直接返回 NULL
    return tok;
}
```

## 四、复杂度

- **时间 O(n)**：每字符至多被碰两次；`strchr(delim, c)` 是 O(|delim|) 小常数。
- **空间 O(1)**（口径：辅助=一个 static 游标指针；**零分配**——token 不复制，借住在原串内存上）。
- **口述模板**："单遍 O(n) 游标推进：跳分隔符、扫到就地把分隔符改 '\0'；空间 O(1) 零分配——代价是 static 非重入 + 破坏原串，工程代码一律用 strtok_r 把游标交给调用者保管。"

## 五、变式迁移

1. **strtok_r**：把 `static *save` 改成出参 `char **saveptr`，调用者自己存游标——可重入、可多串并行，多线程/信号环境唯一选择。
2. **不破坏原串的 split**：出参 `char out[][32]` + 词数返回值，把每个 token 拷进新缓冲区，原串只读。
3. **分隔符集合查表**：delim 换成 256 字节标志数组，判分隔符 O(1)，替代 strchr。
