 <div align="center">

# ESP32-S31 Development Board

### ESP32-S31 多功能开发板 · 小智 AI 语音助手 · 配套源码与开发教程

面向嵌入式开发、AI 语音交互及物联网应用的综合开发平台

<p>
  <img src="https://img.shields.io/badge/MCU-ESP32--S31-blue" />
  <img src="https://img.shields.io/badge/Framework-ESP--IDF-green" />
  <img src="https://img.shields.io/badge/Language-C-orange" />
  <img src="https://img.shields.io/badge/Source%20Code-Open%20Source-brightgreen" />
</p>

<p>
  <a href="https://item.taobao.com/item.htm?id=1089764667071">
    <img src="https://img.shields.io/badge/淘宝-立即购买开发板-FF6A00?style=for-the-badge&logo=taobao&logoColor=white" />
  </a>
  &nbsp;
  <a href="https://www.bilibili.com/video/BV1jAHD6fE13/">
    <img src="https://img.shields.io/badge/Bilibili-观看功能演示-00A1D6?style=for-the-badge&logo=bilibili&logoColor=white" />
  </a>
</p>

</div>

---

## 📌 开发板介绍

<p align="center">
  <img src="assets/board_promo.png" width="100%" />
</p>

ESP32-S31 Development Board 是一款基于 **ESP32-S31-WROOM-3** 的多功能嵌入式开发板。

开发板集成显示、音频、传感器、无线通信及执行器控制等多种硬件资源，并配套提供完整的软件工程和开发教程。

通过统一的硬件平台，开发者可以学习 ESP32-S31 芯片及 ESP-IDF 开发框架，也可以基于现有工程进行二次开发，快速实现自己的嵌入式应用。

**项目特点：**

- 多种常用外设集成，减少外围电路搭建工作
- 配备显示、音频及传感器模块，适合综合应用开发
- 提供小智 AI 语音助手适配工程
- 开放软件源码及硬件原理图
- 配套视频教程，方便入门和进一步开发

## 🎬 开发板功能演示

通过实际运行视频，了解开发板的外观、硬件资源及功能表现。

<p align="center">
  <a href="https://www.bilibili.com/video/BV1jAHD6fE13/">
    <img src="assets/board_promo.png" width="85%" alt="ESP32-S31 开发板功能演示" />
  </a>
</p>

<p align="center">
  <a href="https://www.bilibili.com/video/BV1jAHD6fE13/">
    ▶ 点击观看开发板完整功能演示（约 2 分 30 秒）
  </a>
</p>

## ✨ 核心硬件资源

<p align="center">
  <img src="assets/board_features.png" width="100%" />
</p>

开发板集成了多种常用硬件模块及扩展接口：

| 硬件模块 | 功能说明 |
|---|---|
| ESP32-S31-WROOM-3 | 主控芯片 |
| TFT 彩屏 | 240 × 240 显示 |
| 音频 CODEC | 音频录制与播放 |
| 麦克风 / 喇叭 | 音频输入与输出 |
| USB 接口 | 下载、串口通信、USB HOST |
| TF 卡接口 | FATFS 文件存储 |
| 三轴加速度计 | 姿态与运动检测 |
| NTC 温度传感器 | 温度检测 |
| 红外收发 | 红外信号收发 |
| RGB LED | WS2812 全彩灯珠 × 3 |
| 电机接口 | 直流电机调速控制 |
| 舵机接口 | 舵机控制 |
| EC11 编码器 | 导航、调节与确认 |
| 扩展 GPIO | 外设扩展与二次开发 |

## 📊 产品技术参数

<p align="center">
  <img src="assets/board_specs.png" width="100%" />
</p>

## 🤖 小智 AI 语音助手

<p align="center">
  <img src="assets/application_scenarios.png" width="100%" />
</p>

本项目提供基于小智 ESP32 工程适配的 ESP32-S31 开发板软件工程。

在原有小智项目基础上，完成对应开发板的板级适配，使开发板能够运行小智 AI 语音助手相关功能。

开发者可以直接参考现有工程，了解 ESP32-S31 平台下的音频、显示及外设应用，也可以在此基础上进行功能扩展。

## 💻 软件源码

<badge color="success">源码已开放</badge>

本仓库已提供 ESP32-S31 小智 AI 语音助手适配工程，方便开发者下载、编译、运行及二次开发。

**源码位置：**

```text
projects/
└── 00xiaozhi-esp32s31/
    ├── components/
    ├── main/
    ├── docs/
    ├── sdkconfig
    └── ...
```

**源码获取：**

直接克隆本仓库：

```bash
git clone https://github.com/songxiaohei/esp32s31_board.git
```

进入小智工程目录：

```bash
cd esp32s31_board/projects/00xiaozhi-esp32s31
```

**开发环境：**

- 主控平台：ESP32-S31
- 开发框架：ESP-IDF
- 编程语言：C
- 操作系统：FreeRTOS
- 开发工具：ESP-IDF / VS Code

> 工程基于小智 ESP32 项目进行开发板适配。使用前请参考工程内的说明文档，并按照对应 ESP-IDF 版本配置开发环境。

## 📚 配套开发教程

除了提供软件源码，还录制了配套开发视频，帮助开发者了解开发环境搭建、工程配置及实际开发过程。

<p align="center">
  <a href="https://www.bilibili.com/video/BV1f3JY6kEuD/">
    <img src="https://img.shields.io/badge/Bilibili-观看开发教程-00A1D6?style=for-the-badge&logo=bilibili&logoColor=white" />
  </a>
</p>

**视频教程：**

[点击进入 Bilibili 开发教程](https://www.bilibili.com/video/BV1f3JY6kEuD/)

## 🚀 应用场景

<p align="center">
  <img src="assets/application_scenarios.png" width="100%" />
</p>

开发板可用于以下方向的学习和项目开发：

- ESP32-S31 嵌入式系统开发
- 小智 AI 语音助手及音频交互
- 音频采集与播放
- 智能家居与物联网设备
- 传感器数据采集
- 电机与执行器控制
- 嵌入式 UI 与交互应用
- 摄像头与图像采集应用

## 📁 项目目录

```text
esp32s31_board/
├── assets/                       # 产品图片及媒体资源
├── projects/
│   └── 00xiaozhi-esp32s31/       # 小智 AI 语音助手适配工程
└── README.md
```

## 🛒 获取开发板与技术支持

<p align="center">
  <img src="assets/board_promo.png" width="85%" />
</p>

如果你希望使用本开发板进行 ESP32-S31 学习、小智 AI 语音助手开发或嵌入式项目实践，可以通过淘宝店铺购买配套开发板。

<div align="center">

<a href="https://item.taobao.com/item.htm?id=1089764667071">
  <img src="https://img.shields.io/badge/淘宝-点击购买开发板-FF6A00?style=for-the-badge&logo=taobao&logoColor=white" />
</a>

</div>

**购买后可获得：**

- ESP32-S31 实物开发板
- 配套软件工程及源码
- 视频开发教程
- 后续开发资料更新

下单后可联系客服，加入专属技术服务群，获取开发交流与技术支持。

## 📄 开源说明

本项目开放以下内容：

- ESP32-S31 小智 AI 语音助手适配软件工程
- 相关软件开发资料
- 开发板硬件原理图

以下硬件设计资料暂不开放：

- PCB Layout 源文件
- Gerber 文件
- PCB 生产相关设计文件

软件工程基于小智 ESP32 项目进行适配，原项目及第三方组件的版权声明和许可证请以各自目录中的 LICENSE 文件为准。

---

<div align="center">

**ESP32-S31 Development Board**

让 ESP32-S31 开发与应用更加简单

<a href="https://github.com/songxiaohei/esp32s31_board">GitHub 源码仓库</a>
&nbsp; | &nbsp;
<a href="https://www.bilibili.com/video/BV1jAHD6fE13/">功能演示</a>
&nbsp; | &nbsp;
<a href="https://item.taobao.com/item.htm?id=1089764667071">购买开发板</a>

</div>
