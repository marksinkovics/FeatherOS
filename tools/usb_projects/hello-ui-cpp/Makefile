FLAGS = -DARCH_x86_64 -fno-exceptions -fno-rtti

build/hello: main.cpp
	mkdir -p build
	c++ -g -O0 $(FLAGS) main.cpp /opt/lib/libfeatheros_user.a -o build/hello

clean:
	rm -rf build/hello

.PHONY: clean
