hello: main.swift toolkit.h module.modulemap Toolkit.apinotes compile.rsp link.rsp
	swift-frontend @compile.rsp
	ld.lld @link.rsp

clean:
	rm -f hello hello.o

.PHONY: clean
