# KMP 字符串匹配

> **卡头**：口述｜LC28 找出字符串中第一个匹配项下标｜F7 字符串族｜批 B4｜Medium｜C++（C 风格）
> **实证**：字符串匹配高频口述题
> **定位**：口述预案——暴力 O(nm) 人人会写，KMP 的考点是 next 数组（前缀函数）把失配时的模式串回退从"逐格试"降到 O(1)，整体 O(n+m)。

## 一、题目解析

- **输入**：主串 `s`（长 n）、模式串 `p`（长 m）。
- **输出**：p 在 s 中第一次出现的起始下标；不出现返回 -1。
- **约束确认**：
  1. p 为空？→ 约定返回 0。
  2. 暴力 O(nm) 行不行？→ 行，但被问"能不能更快"就是 KMP 的入场。
  3. next 数组存什么？→ 每个位置 k：p[0..k] 的最长相等真前后缀长度。
- **一句话考什么**：前缀函数（next）的构建 + 失配时用 next 让主串指针不回退。

## 二、解题思路

暴力匹配的浪费：主串失配后，主串指针 i 要退回去重比，前面的比较全白费。KMP 的观察：模式串自身有对称性——p 的前缀等于后缀时，失配后模式串可以"滑"到一个位置，让已知相等的部分自动对齐，**主串指针 i 永不回退**。

next[k] = 子串 p[0..k] 的最长真前缀=真后缀长度。失配发生在 p[k] 时，模式串回退到 next[k-1] 而不是从头试：

```
p = "abab"
next[0]=0   "a"     单字符无真前后缀
next[1]=0   "ab"    无前=后
next[2]=1   "aba"   前缀"a" = 后缀"a"
next[3]=2   "abab"  前缀"ab" = 后缀"ab"

匹配 s="ababab" 打 p="abab"：
某次失配在 p[3] → k 回退到 next[2]=1，p[1] 直接对齐 s[i]——
主串 i 一动不动，只有模式串在滑
```

**不变量**：匹配循环里 `p[0..k-1]` 恒等于 `s[i-k..i-1]`——失配时只需调整 k，不用动 i。

## 三、代码

### 面试清爽版（完整可编译）

```cpp
#include <cstring>
#include <vector>
using namespace std;

/* next[k] = p[0..k] 的最长相等真前后缀长度 */
static void buildNext(const char *p, vector<int> &next) {
    int m = (int)next.size();
    next[0] = 0;
    for (int i = 1, k = 0; i < m; i++) {
        while (k > 0 && p[i] != p[k]) k = next[k - 1];
        if (p[i] == p[k]) k++;
        next[i] = k;
    }
}

int kmpSearch(const char *s, const char *p) {
    int n = strlen(s), m = strlen(p);
    if (m == 0) return 0;
    vector<int> next(m);
    buildNext(p, next);
    for (int i = 0, k = 0; i < n; i++) {
        while (k > 0 && s[i] != p[k]) k = next[k - 1];
        if (s[i] == p[k]) k++;
        if (k == m) return i - m + 1;
    }
    return -1;
}
```

### 新手教学版

```cpp
static void buildNext(const char *p, vector<int> &next) {
    int m = (int)next.size();
    next[0] = 0;                            // 单字符无真前后缀
    for (int i = 1, k = 0; i < m; i++) {
        // k 是"已匹配前缀长度"；对不上就沿 next 链往前滑——这步本身就是一次小 KMP
        while (k > 0 && p[i] != p[k]) k = next[k - 1];
        if (p[i] == p[k]) k++;
        next[i] = k;
    }
}

int kmpSearch(const char *s, const char *p) {
    int n = strlen(s), m = strlen(p);
    if (m == 0) return 0;
    vector<int> next(m);
    buildNext(p, next);
    for (int i = 0, k = 0; i < n; i++) {
        while (k > 0 && s[i] != p[k]) k = next[k - 1];  // 关键 why：i 永不回退，
                                                          // 只滑模式串——O(n+m) 的来源
        if (s[i] == p[k]) k++;
        if (k == m) return i - m + 1;      // k 走满 m 位 = 命中
    }
    return -1;
}
```

## 四、复杂度

- **时间 O(n+m)**：buildNext O(m) + 匹配 O(n)——主串 i 只进不退；对比暴力 O(nm)。
- **空间 O(m)**（口径：next 数组是辅助空间，长度=模式串长 m）。
- **口述模板**："先对模式串自匹配建 next（最长相等前后缀），匹配时失配就 k=next[k-1] 滑模式串、主串指针不回退；建表 O(m) + 匹配 O(n) = O(n+m)，省在不重复比较主串已读过的前缀。"

## 五、变式迁移

1. **找出所有出现位置**：命中后不 return，`k = next[k-1]` 继续滑，收集全部起点。
2. **strstr 面试策略**：现场先写暴力嵌套循环，被问优化再口述 KMP——多数嵌入式岗暴力即给分。
3. **循环节判断**：若 `m % (m - next[m-1]) == 0`，则 p 由长度 m-next[m-1] 的单元重复构成。
