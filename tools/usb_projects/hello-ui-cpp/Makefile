FLAGS = -DARCH_x86_64 -fno-exceptions -fno-rtti

hello: main.cpp
	c++ $(FLAGS) main.cpp /opt/lib/libfeatheros_user.a -o hello

clean:
	rm -f hello

.PHONY: clean
