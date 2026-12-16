# Build rules for the UVIEMON user manual, mirroring the style of the
# sibling SM_NET manual's Makefile and keeping the PDF inside the tree.

TEX := usermanual.tex
JOB := usermanual
OUTPUT := UVIEMON-UVIE-UM-001.pdf

DOCS_DIR := .
OUTPUT_PATH := $(DOCS_DIR)/$(OUTPUT)

.PHONY: all clean FORCE

all: $(OUTPUT_PATH)

FORCE:

$(OUTPUT_PATH): $(TEX) FORCE
	rm -f $(OUTPUT_PATH)
	for pass in 1 2 3 4 5 6; do \
		xelatex $(TEX); \
		makeglossaries $(JOB); \
		biber $(JOB); \
	done
	xelatex $(TEX)
	mv $(JOB).pdf $(OUTPUT_PATH)

clean:
	find . -maxdepth 1 -type f -name '$(JOB).*' ! -name '$(TEX)' -delete
