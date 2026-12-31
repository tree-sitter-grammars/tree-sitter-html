/**
 * @file HTML grammar for tree-sitter
 * @author Max Brunsfeld <maxbrunsfeld@gmail.com>
 * @author Amaan Qureshi <amaanq12@gmail.com>
 * @license MIT
 */

/// <reference types="tree-sitter-cli/dsl" />
// @ts-check

export default grammar({
  name: 'html',

  extras: _ => [
    /\s+/,
  ],

  externals: $ => [
    $._start_tag_name,
    $._script_start_tag_name,
    $._style_start_tag_name,
    $._end_tag_name,
    $.erroneous_end_tag_name,
    '/>',
    $._implicit_end_tag,
    $.raw_text,
    $.comment,
  ],

  rules: {
    document: $ => repeat($._node),

    doctype: $ => seq(
      '<!',
      alias($._doctype, 'doctype'),
      /[^>]+/,
      '>',
    ),

    _doctype: _ => /[Dd][Oo][Cc][Tt][Yy][Pp][Ee]/,

    _node: $ => choice(
      $.comment,
      $.doctype,
      $.entity,
      $.text,
      $.element,
      $.script_element,
      $.style_element,
      $.erroneous_end_tag,
    ),

    element: $ => choice(
      seq(
        $.start_tag,
        repeat($._node),
        choice($.end_tag, $._implicit_end_tag),
      ),
      $.self_closing_tag,
    ),

    script_element: $ => seq(
      alias($.script_start_tag, $.start_tag),
      optional($.raw_text),
      $.end_tag,
    ),

    style_element: $ => seq(
      alias($.style_start_tag, $.start_tag),
      optional($.raw_text),
      $.end_tag,
    ),

    start_tag: $ => seq(
      '<',
      alias($._start_tag_name, $.tag_name),
      repeat($.attribute),
      '>',
    ),

    script_start_tag: $ => seq(
      '<',
      alias($._script_start_tag_name, $.tag_name),
      repeat($.attribute),
      '>',
    ),

    style_start_tag: $ => seq(
      '<',
      alias($._style_start_tag_name, $.tag_name),
      repeat($.attribute),
      '>',
    ),

    self_closing_tag: $ => seq(
      '<',
      alias(
        choice($._start_tag_name, $._script_start_tag_name, $._style_start_tag_name),
        $.tag_name,
      ),
      repeat($.attribute),
      '/>',
    ),

    end_tag: $ => seq(
      '</',
      alias($._end_tag_name, $.tag_name),
      '>',
    ),

    erroneous_end_tag: $ => seq(
      '</',
      $.erroneous_end_tag_name,
      '>',
    ),

    attribute: $ => seq(
      $.attribute_name,
      optional(seq(
        '=',
        choice(
          $.attribute_value,
          $.quoted_attribute_value,
        ),
      )),
    ),

    attribute_name: _ => /[^<>"'/=\s]+/,

    attribute_value: _ => /[^<>"'=\s][^<>"'\s]*/,

    // Named entities need the semicolon, except for some very common ones.
    entity: _ => token(choice(
      /&#([xX][0-9a-fA-F]{1,6}|[0-9]{1,7});?/,
      /&[A-Za-z][A-Za-z0-9]{1,30};/,
      /&(amp|copy|gt|lt|nbsp|quot|reg)/,
    )),

    quoted_attribute_value: $ => choice(
      seq('\'', optional(alias(token.immediate(/[^']+/), $.attribute_value)), '\''),
      seq('"', optional(alias(token.immediate(/[^"]+/), $.attribute_value)), '"'),
    ),

    // `<` and `&` are text unless they can start a tag or an entity.
    text: _ => {
      const char = /[^<&\s]|<+[^<&\sA-Za-z\/!?]|&+[^<&\sA-Za-z#]/;
      const space = /[<&]*\s/;
      return token(choice(
        seq(char, optional(seq(repeat(choice(char, space)), char))),
        seq(/[<&]+\s/, repeat(choice(char, space)), char),
        '&',
      ));
    },
  },
});
