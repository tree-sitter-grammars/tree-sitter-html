package tree_sitter_html_test

import (
	"testing"

	tree_sitter_html "github.com/tree-sitter-grammars/tree-sitter-html/bindings/go"
	tree_sitter "github.com/tree-sitter/go-tree-sitter"
)

func TestCanLoadGrammar(t *testing.T) {
	language := tree_sitter.NewLanguage(tree_sitter_html.Language())
	if language == nil {
		t.Errorf("Error loading HTML grammar")
	}
}
