include NickelHook/NickelHook.mk

override LIBRARY  := libbionickobo.so
override SOURCES  += src/bionickobo.cc 
override CFLAGS   += -Wall -Wextra -Werror
override CXXFLAGS += -Wall -Wextra -Werror -Wno-missing-field-initializers

include NickelHook/NickelHook.mk
