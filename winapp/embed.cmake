# 把 index.html 的字节转成 C++ 数组头文件（构建时运行）
# 用法: cmake -DINPUT=<index.html> -DOUTPUT=<embedded_html.h> -P embed.cmake
file(READ "${INPUT}" HEXDATA HEX)
string(REGEX REPLACE "(..)" "0x\\1," BYTES "${HEXDATA}")
string(REGEX REPLACE "((0x..,){20})" "\\1\n" BYTES "${BYTES}")
file(WRITE "${OUTPUT}"
  "/* 自动生成，请勿手动修改：来自 index.html */\n"
  "#pragma once\n"
  "static const unsigned char kIndexHtml[] = {\n${BYTES}0x00\n};\n"
  "static const unsigned int kIndexHtmlLen = sizeof(kIndexHtml) - 1;\n")
