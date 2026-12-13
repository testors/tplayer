# Writes a C++ file holding a binary file as a byte array:
#   cmake -DINPUT=file -DOUTPUT=file.cpp -DNAME=kSymbol -P embed.cmake
file(READ "${INPUT}" hex HEX)
string(LENGTH "${hex}" len)
math(EXPR size "${len} / 2")
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," bytes "${hex}")
string(REGEX REPLACE "(0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,)" "\\1\n" bytes "${bytes}")
file(WRITE "${OUTPUT}" "// Generated from ${INPUT}\nnamespace tp {\nextern const unsigned char ${NAME}[] = {\n${bytes}\n};\nextern const unsigned int ${NAME}Size = ${size};\n}\n")
