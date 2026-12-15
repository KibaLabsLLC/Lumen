`//pdf` contains the PDF plugin, its Blink-based replacement, as well as PDF
utility functions that leverage PDFium. It can use low-level components that
live below the content layer, as well as other foundational code like
lives above the content layer. Code that lives above the content layer should
sandboxed child processes.
