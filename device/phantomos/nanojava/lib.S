@ Nano-Java's class library, a JAR. Linux reads it from the card when it is needed.
	.section .rodata
	.balign 4
	.global classlib, classlib_end
classlib:
	.incbin "classlib.jar"
classlib_end:
