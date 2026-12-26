build/hello: main.swift toolkit.h module.modulemap Toolkit.apinotes compile.rsp link.rsp
	mkdir -p build
	swift-frontend @compile.rsp
	ld.lld @link.rsp

clean:
	rm -rf build/hello build/hello.o

.PHONY: clean
