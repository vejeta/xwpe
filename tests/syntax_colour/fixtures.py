"""One source fixture per syntax_def group (key = the group's first extension).

The colours the highlighter paints for each fixture are recorded in
golden.txt; test_syntax_colour_golden.py compares them.  Editing a fixture
changes its golden, so a change here is a change of the golden too.
"""

FIX = {}

FIX[".c"] = r'''/* def: fake_c */
#define MAXN 10
typedef struct foo foo_t;
typedef int (*cb_t)(int);
struct stat st;
struct point { int x; };
enum color { RED, GREEN };
int add(int a, int b)
{
 return a + b;
}
int proto(int);
int knr(a, b) int a; char *b;
{
 return a;
}
static const char *s = "int not_in_string(void) {";
int g_counter = 0;
'''

FIX[".C"] = r'''namespace ns {
template <class T>
class Box : public Base {
public:
 Box(int a) : v(a), w{0} { }
 int get() const { return v; }
 void put(int a);
private:
 int v;
};
void Box::put(int a) { v = a; }
int safe(int a) noexcept requires(true);
}
struct stat st;
int main(int argc, char **argv)
{
 call_me(1);
 return 0;
}
'''

FIX[".f"] = r'''C     comment subroutine fake
      PROGRAM MAIN
      CALL FOO(1)
      END
      SUBROUTINE FOO(N)
      INTEGER N
      END SUBROUTINE FOO
      FUNCTION BAR(X)
      BAR = X
      END
'''

FIX[".p"] = r'''program Demo;
type
  Rec = record
    a: integer;
  end;
var x: integer;
procedure Hello(n: integer);
begin
  writeln(n mod 2);
end;
function Twice(n: integer): integer;
begin
  Twice := n * 2;
end;
begin
  Hello(1);
end.
'''

FIX[".py"] = r'''import os

class Widget(Base):
    """def fake_doc(self): pass"""
    def paint(self, d={}):
        return d

    @staticmethod
    def make():
        pass

def helper(x):
    # def fake_comment():
    return x

async def runner():
    pass
'''

FIX[".tex"] = r'''\documentclass{article}
\newcommand{\foo}{bar}
\begin{document}
\section{Intro}
text
\end{document}
'''

FIX[".pl"] = r'''package Foo::Bar;
use strict;
sub new { my $c = shift; return bless {}, $c; }
sub get_x {
    my $self = shift;
    # sub fake_comment
    return $self->{x};
}
1;
'''

FIX[".cob"] = r'''       IDENTIFICATION DIVISION.
       PROGRAM-ID. HELLO.
       PROCEDURE DIVISION.
       MAIN-PARA.
           DISPLAY "HI".
           STOP RUN.
'''

FIX[".java"] = r'''package a.b;
public class Foo extends Bar implements Baz {
    private int x;
    public Foo(int x) { this.x = x; }
    public int get() throws IOException {
        return x;
    }
    @Override
    public String toString() { return "x"; }
    interface Inner { void m(); }
    static <T> List<T> of(T a) { return null; }
    enum Mode { FAST, SLOW }
}
'''

FIX[".sh"] = r'''#!/bin/sh
# function fake_comment
function greet {
  echo hi
}
cleanup() {
  rm -f x
}
greet
'''

FIX[".html"] = '''<html>
<head><title>x</title></head>
<body><div class="a">text</div></body>
</html>
'''

FIX[".mk"] = '''CC = gcc
all: prog
define HELP
echo hi
endef
prog: main.o
\t$(CC) -o $@ $^
'''

FIX[".sql"] = '''CREATE TABLE t (id INT);
CREATE FUNCTION f() RETURNS INT AS $$ SELECT 1 $$;
SELECT a FROM t UNION SELECT b FROM u;
'''

FIX[".bas"] = '''REM sub fake
SUB Hello(n)
  PRINT n
END SUB
FUNCTION Twice(n)
  Twice = n * 2
END FUNCTION
DEF FNA(x) = x
'''

FIX[".bbx"] = '''REM def fake
DEF FNA(X) = X
FN B
'''

FIX[".f90"] = r'''module m
  implicit none
contains
  subroutine foo(n)
    integer :: n
  end subroutine foo
  function bar(x) result(r)
    real :: x, r
    r = x
  end function bar
end module m
program main
  call foo(1)
end program main
'''

FIX[".pp"] = r'''program Demo;
type
  TObj = class
    procedure Hello;
  end;
procedure TObj.Hello;
begin
end;
function Twice(n: integer): integer;
begin
  Twice := n * 2;
end;
begin
end.
'''

FIX[".php"] = r'''<?php
namespace App;
class Foo extends Bar {
    public function get(int $a): ?string { return null; }
    private static function make(): static { return new static; }
}
function helper($x) { return $x; }
interface I { }
'''

FIX[".pro"] = '''; function fake in a comment
FUNCTION Foo, a
  RETURN, a
END
PRO Bar, x
END
'''

FIX[".e"] = '''class FOO
feature
  make is
    do
    end
end
'''

FIX[".sm"] = '''macro foo
  1 + 2
'''

FIX[".tcl"] = r'''namespace eval ns {
}
proc greet {name} {
    puts "hi $name"
}
proc add {a b} { expr {$a + $b} }
'''

FIX[".a68"] = '''MODE POINT = STRUCT (INT x, y);
PROC add = (INT a, b) INT: a + b;
BEGIN print(add(1, 2)) END
'''

FIX[".go"] = r'''package main

type Foo struct {
	x int
}

type I interface {
	M()
}

func (f *Foo) Get() int {
	return f.x
}

func main() {
	call()
}
'''

FIX[".rs"] = r'''struct Foo { x: i32 }
struct Unit;
enum E { A, B }
trait T { fn m(&self); }
impl<T> Trait for Foo<T> {
    fn get(&self) -> i32 { 0 }
}
impl Foo {
    pub fn new() -> Self { Foo { x: 0 } }
}
mod inner { }
fn main() { call(); }
'''

FIX[".scala"] = r'''package demo
object Main {
  def main(args: Array[String]): Unit = { println("x") }
  def add(a: Int, b: Int): Int = a + b
  class Inner
}
trait T { def m: Int }
case class P(x: Int)
'''
