# S-40｜IP 地址与整数互转

> **卡头**：S-40｜点分十进制 ⇄ uint32｜F7 字符串族｜批 B3｜Medium｜C++（C 风格）
> **实证**：网络岗身份题（与 htons/字节序 S-16 同场挂接）
> **定位**：inet_aton / inet_ntoa 的手写版——四段移位拼 32 位 + 每段 0-255 合法性校验，笔试最爱出成"找非法 IP"变体。

## 一、题目解析

- **输入 A→I**：点分十进制串 "192.168.1.5"；**输出**：成功返回 true 且 `*out` = uint32（0xC0A80105）。
- **输入 I→A**：uint32；**输出**：点分串写入调用者 buf。
- **约束确认**：
  1. 每段范围？→ **必须 0~255**，超了非法。
  2. 段数？→ 必须正好 4 段；"1..2"、"1."、"1.2.3" 都非法。
  3. 非法输入怎么办？→ A→I 用返回 bool 报错，绝不静默返回错值。
- **一句话考什么**：解析（切段+数值化+校验）与拼装（移位+格式化）的双向能力。

## 二、解题思路

A→I 就是 S-13 atoi 的骨架跑四遍：逐字符累积当前段值，遇 '.' 结算一段（校验后拼进结果），遇 '\0' 结算末段。先到的段占高位：

```
"192.168.1.5"
段1 192 →  val = 192<<24        = 0xC0000000
段2 168 →  val |= 168<<16       = 0xC0A80000
段3   1 →  val |= 1<<8          = 0xC0A80100
段4   5 →  val |= 5             = 0xC0A80105
```

高字节段 = 网络序首字节——这正是 inet_aton 的本质，不是巧合。
I→A 反向：`>>24`、`>>16 & 0xFF`、`>>8 & 0xFF`、`& 0xFF` 逐字节取出，点号拼字符串。

**不变量**：每结算完一段，val 的低 `8×seg` 位就是已结算段的大端拼装；四段结算完即完整 IP。

## 三、代码

### 面试清爽版

```cpp
#include <cstdint>
#include <cstdio>

bool ip2int(const char *s, uint32_t *out)
{
    uint32_t val = 0;
    int seg = 0, segv = 0, segn = 0;
    for (;; s++) {
        char c = *s;
        if (c >= '0' && c <= '9') {
            segv = segv * 10 + (c - '0');
            if (++segn > 3) return false;
        } else if (c == '.' || c == '\0') {
            if (segn == 0 || segv > 255) return false;
            val = (val << 8) | (uint32_t)segv;
            seg++; segv = 0; segn = 0;
            if (c == '\0') break;
        } else {
            return false;
        }
    }
    if (seg != 4) return false;
    *out = val;
    return true;
}

void int2ip(uint32_t ip, char *buf)
{
    sprintf(buf, "%u.%u.%u.%u",
            ip >> 24, (ip >> 16) & 0xFF, (ip >> 8) & 0xFF, ip & 0xFF);
}
```

### 新手教学版

```cpp
bool ip2int(const char *s, uint32_t *out)
{
    uint32_t val = 0;                 // 每结算一段就 <<8 腾低字节，先到的段占高位
    int seg = 0, segv = 0, segn = 0;  // seg=已结算段数 segv=当前段值 segn=当前段位数

    for (;; s++) {
        char c = *s;
        if (c >= '0' && c <= '9') {
            segv = segv * 10 + (c - '0');   // 累积式复用 S-13 atoi
            if (++segn > 3) return false;   // 段超 3 位必 >255，早退
        } else if (c == '.' || c == '\0') {
            if (segn == 0) return false;    // 空段："1..2" / "1." / ".1"——最高频漏判
            if (segv > 255) return false;   // 每段 0-255 硬校验
            val = (val << 8) | (uint32_t)segv;
            seg++; segv = 0; segn = 0;
            if (c == '\0') break;           // 末段靠 '\0' 哨兵结算
        } else {
            return false;                    // 杂字符直接判负
        }
    }
    if (seg != 4) return false;              // "1.2.3" / "1.2.3.4.5" 放循环外终检
    *out = val;
    return true;
}
```

## 四、复杂度

- **时间 O(n)**：n=串长（≤15），每字符一次分类，校验与解析同遍完成。
- **空间 O(1)**（口径：辅助=四个标量；*out 与 buf 都是调用者的输出空间，不计辅助）。
- **口述模板**："单遍 O(n)：逐字符累积段值，'.' 和 '\0' 统一结算，校验空段 / 0-255 / 恰好四段；每段 <<8|segv 拼成大端序——和 inet_aton 同构，网络字节序是本质。"

## 五、变式迁移

1. **拒绝前导零**：段首位是 '0' 且段长 >1（如 "01"）→ 判非法，严格版 IP 校验。
2. **带端口**：最后一段后遇 ':' 再跑一遍 atoi 累积段值，校验 0-65535。
3. **内网/广播判定**：拼出 uint32 后与 `0xC0A80000`、`0x0A000000` 等网段做掩码比较，识别私网地址。
