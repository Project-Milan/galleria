# Embeds a text file as a C++ string constant.
#   cmake -DIN=<file> -DOUT=<file.cpp> -DNAMESPACE=<ns> -DSYMBOL=<name> -P embed_text.cmake
file(READ "${IN}" content)
string(FIND "${content}" ")EMBED\"" clash)
if(NOT clash EQUAL -1)
    message(FATAL_ERROR "${IN} contains the raw-string delimiter )EMBED\"")
endif()
set(text "// Generated from ${IN} by cmake/embed_text.cmake — edit the source file instead.\n")
string(APPEND text "namespace ${NAMESPACE} {\nextern const char* const ${SYMBOL};\nconst char* const ${SYMBOL} = R\"EMBED(${content})EMBED\";\n}\n")
file(WRITE "${OUT}.tmp" "${text}")
file(COPY_FILE "${OUT}.tmp" "${OUT}" ONLY_IF_DIFFERENT)
file(REMOVE "${OUT}.tmp")
