# ProjNXP 两个工程：改了什么、怎么用

> 对应 EEWORLD × DigiKey × NXP 的 FRDM-MCXA366 活动两篇测评帖。
> 两个工程都是在 MCUXpresso Config Tools 生成的 led_blinky 骨架上改出来的，
> 板级目录（frdmmcxa366/）里的 pin_mux、clock_config、board.c 没有手改，
> 应用代码全部放在工程根目录的 app_main.c 里。

---

## 一、Projtext1 —— 第一篇：开发板上手与板载资源体验

### 现象（上电后）
1. 串口（115200-8-N-1）先打印一段横幅：

```
================================================
 FRDM-MCXA366 | Projtext1 board bring-up demo
================================================
 Core clock : 240000000 Hz
 Debug UART : LPUART2, 115200-8-N-1
 RGB LED    : RED=P3_18 GREEN=P3_19 BLUE=P3_21 (active low)
 Keys       : SW2=P1_7 (change mode) SW3=P0_6 (counter)
 LED mode   : cycle(R-G-B)
------------------------------------------------
```

2. 默认进入 cycle(R-G-B) 模式，红→绿→蓝每 500 ms 换一种颜色。
3. 每按一次 **SW2**，模式在 cycle(R-G-B) → red steady → green steady → blue steady → all off
   之间循环，串口打印 [SW2] LED mode -> ...。
4. 每按一次 **SW3**，串口打印 [SW3] pressed, count = N，N 从 1 递增。

### 关键点（正好是第一篇要写的技术点）
| 项目 | 做法 |
| --- | --- |
| 工程时钟 | BOARD_InitHardware() 里调 BOARD_InitBootClocks()，走 BOARD_BootClockPLL240M()，SystemCoreClock = 240000000 |
| 串口为什么还是 115200 | BOARD_InitDebugConsole() 用 kFRO_LF_DIV_to_LPUART2，FRO_LF_DIV 固定 12 MHz，与 MAIN_CLK 无关 |
| 点亮 LED | LOGIC_LED_ON = 0，低电平点亮；三个灯分别是 GPIO3_18 / GPIO3_19 / GPIO3_21 |
| 读按键 | GPIO_PinRead(BOARD_SW2_GPIO, BOARD_SW2_GPIO_PIN) == 0 判按下；板上有外部上拉，pin_mux 里内部上拉是关掉的 |
| 消抖与节拍 | 主循环 10 ms 一拍，连续 3 拍（30 ms）电平一致才认账；延时用 SDK_DelayAtLeastUs(ms*1000, SystemCoreClock) |

> 注意：没有用 SysTick 中断。骨架里的 led_blinky/peripherals.c 已从 CMakeLists.txt 移除
> （它的 SYSTICK_TICKS 是按 12 MHz 写死的，改到 240 MHz 会变成 50 ms 中断一次）。
> 工程根目录的 led_blinky.c 也一并不再参与编译，留在磁盘上不影响构建。

### 文件改动清单
- app_main.c（新增，约 4 KB）：按键扫描、LED 状态机、串口打印、主循环。
- frdmmcxa366/led_blinky/hardware_init.c（重写）：串口 + RGB + 按键 + 240 MHz。
- CMakeLists.txt：mcux_add_source(SOURCES app_main.c)，去掉 led_blinky/peripherals.c。

---

## 二、Projtext2 —— 第二篇：基于板载资源的温度监测小应用

### 现象（上电后）
1. 串口打印横幅，然后：
   - 成功：[OK ] P3T1755 ready at dynamic address 0x08
   - 失败：[ERR] P3T1755 init failed, code = N
2. 段码 LCD 默认显示当前温度，格式 25.3 C（最右位是摄氏度符号 C）。
3. 每 500 ms 采样一次，串口打印：
   [CUR] cur=25.3 C  max=25.7 C  min=24.8 C  limit=28.0 C
4. **SW2** 切换显示页，LCD 最左位会显示页标：

   | 页 | 最左位 | 显示内容 |
   | --- | --- | --- |
   | CUR | 空 | 当前温度 |
   | MAX | H | 最高温度 |
   | MIN | L | 最低温度 |
   | LIMIT | S | 上限阈值 |

5. **SW3** 把上限从 25.0 °C 起每次 +1.0 °C，到 35.0 °C 后回卷到 25.0 °C。
6. RGB LED 指示状态：绿=正常、红=当前温度超过上限、蓝=低于 18.0 °C。

### 接线 / 资源占用
| 资源 | 引脚 | 说明 |
| --- | --- | --- |
| P3T1755 温度传感器 | P1_8 = I3C0_SDA，P1_9 = I3C0_SCL | 板上 I3C 总线，动态地址 0x08，静态地址 0x48 |
| 段码 LCD（OD-6010） | P0_12 ~ P0_23（段）、P0_24 ~ P0_27（COM0~3） | ALT9，1/4 duty、1/3 bias |
| RGB LED | P3_18 / P3_19 / P3_21 | 低电平点亮 |
| 按键 | SW2 = P1_7，SW3 = P0_6 | 外部上拉，按下为低 |
| 串口 | LPUART2，P2_2 / P2_3 | 115200-8-N-1 |

### 软件结构（app_main.c，约 680 行）
- SLCD_SetLCDPin()：段码引擎的硬件回调，把「第几位、哪几段」翻译成
  SLCD_SetFrontPlaneSegments() 与 SLCD_SetFrontPlaneOnePhase() 对 WF8B[] 的读改写。
- Slcd_AppInit()：SLCD_GetDefaultConfig() → 填 duty / 引脚使能 / 背板 → SLCD_Init() →
  BOARD_SetSlcdBackPlanePhase() → SLCD_Engine_Init() → SLCD_StartDisplay()。
  本板走 LP 分支（FSL_FEATURE_SLCD_LP_CONTROL=1），不要碰 config.clkConfig / config.loadAdjust。
- Slcd_DotOfPos()：小数点图标不是按位数顺序排的（DP1↔引脚 8、DP2↔6、DP3↔4、
  DP4↔10、DP5↔12、DP6↔2），所以按「第 n 位占用的 EFG 引脚 = n*2」反查；
  并且小数点必须在数字之后点亮 —— 数字是整字节写 WF8B，会把圆点所在的相位 A 覆盖掉。
- Slcd_Refresh()：只有「页 + 数值」真的变了才刷屏，避免 500 ms 一次整屏重写造成的闪烁。
- Sensor_Init() / P3T1755_SetDynamicAddress()：完全照搬 SDK 的
  driver_examples/i3c/master_read_sensor_p3t1755，三步 CCC：RSTDAA → SETDASA → 写地址。
- Sensor_Sample()：P3T1755_ReadTemperature() 直接给摄氏度 double，再四舍五入到 0.1 °C
  存成整数，顺带更新 max / min。

### 文件改动清单
- app_main.c（新增，约 18 KB）：全部应用逻辑。
- frdmmcxa366/led_blinky/app.h（追加）：EXAMPLE_MASTER、I3C_MASTER_CLOCK_FREQUENCY、
  SENSOR_SLAVE_ADDR、APP_SLCD_*、LCD 等宏，以及 slcd_lcd_gpio_seg_pin[] 与
  BOARD_SetSlcdBackPlanePhase() 的声明。
- frdmmcxa366/led_blinky/hardware_init.c（重写）：16 kHz FRO + I3C0 时钟 + 全部 pin_mux +
  240 MHz + 调试串口 + SLCD/I3C 复位释放。
- prj.conf（工程根）：新增 6 行组件开关
  （slcd / slcd_engine / slcd_od_6010 / i3c / p3t1755 / inputmux）。
- CMakeLists.txt：mcux_add_source(SOURCES app_main.c)。

---

## 三、构建方式

两个工程都用 VS Code 的 MCUXpresso 扩展直接 Build（CMake preset debug），也验证过命令行：

```
$env:ARMGCC_DIR="C:/Users/27348/.mcuxpressotools/arm-gnu-toolchain-14.2.rel1-mingw-w64-x86_64-arm-none-eabi"
$env:POSTPROCESS_UTILITY="C:/Users/27348/.mcuxpressotools/mcux-fixelf-14.2.3/mcux-fixelf.exe"
$env:MCUX_VENV_PATH="C:/Users/27348/.mcuxpressotools/.mcux-venv-3.12/Scripts"
$env:SdkRootDirPath="c:/nxp/SDK/frdm_mcxa366"
cmake --preset debug
cmake --build --preset debug
```

实测结果（均无 warning）：

| 工程 | m_text | m_data | ELF | BIN |
| --- | --- | --- | --- | --- |
| Projtext1 | 19024 B / 1015 KB | 3184 B / 240 KB | 428,716 B | 20,056 B |
| Projtext2 | 39644 B / 1015 KB | 4928 B / 240 KB | 606,404 B | 42,248 B |

> 如果之前从别的工程拷过 debug/ 目录，CMake 会报
> "The current CMakeCache.txt directory ... is different than the directory ... where CMakeCache.txt was created"，
> 删掉 debug/ 重新 configure 即可（本次已清理两个工程里拷来的旧 debug/）。

---

## 四、还没上板验证、需要实测确认的点

代码能编译、逻辑自洽，但下面几条必须用板子确认后再写进帖子：

1. **段码表**是否与 OD-6010 实物一致（尤其小数点位置与 H/L/S/C 四个字母的形状）。
   如果某位不亮，优先怀疑 slcd_lcd_gpio_seg_pin[] 与实物 COM/SEG 对应关系。
2. **按键电平**：pin_mux 里内部上拉是关的，板上靠外部上拉。按下去读到的应该是 0，
   如果读到一直是 0，说明上拉没生效或按键是低有效反向。
3. **P3T1755 动态地址**：如果出现 [ERR] P3T1755 init failed，先量 P1_8 / P1_9 有没有上拉，
   再确认总线上没有别的 I3C 设备抢地址。
4. **温度读数**：板载传感器测的是器件自身温度，会比环境温度高 1~3 °C 属正常；
   连续运行时可以用来观察「温度缓慢上升」这个现象，正好写进第二篇的连续运行测试。

---

## 五、两篇帖子的对应关系

| 帖子 | 工程 | 帖子里放什么 |
| --- | --- | --- |
| 第一篇 | Projtext1 | 环境搭建 + 下载调试 + 串口/RGB/按键三件事的实测截图（3 张图） |
| 第二篇 | Projtext2 | 温度采集 + 段码显示 + 按键切换 + RGB 阈值 + 连续运行曲线（3 张图） |
