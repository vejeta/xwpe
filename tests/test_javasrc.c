/* test_javasrc.c -- unit test for what a Java source says of its classes.
 * Links we_javasrc.c and the read owner; no editor, no JDK -- always runs (no
 * skip).
 *
 * jdb takes a breakpoint by the class its line was compiled into, so a name
 * read wrong is a breakpoint that never stops.  The names expected here are
 * those of javac's class files; tests/test_java_packages.py stops in the same
 * places with a real jdb.
 */
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "linebuf.h"
#include "../we_javasrc.h"

static int fails;

#define CHECK(cond) \
	do { \
		if (!(cond)) { \
			printf("FAIL %s:%d: %s\n", __func__, __LINE__, #cond); \
			fails++; \
		} \
	} while (0)

static int package_is(const char *text, const char *package)
{
	WpeJavaSource *s = wpe_javasrc_of_text(text, strlen(text), "");
	int same = s && !strcmp(wpe_javasrc_package(s), package);

	if (s && !same)
		printf("package \"%s\"\n", wpe_javasrc_package(s));
	wpe_javasrc_free(s);
	return same;
}

/* The file the texts are said to come from. */
static const char *loose_file = "";

/* The class of the line that holds "HERE" is @name (NULL: none). */
static int class_is(const char *text, const char *name)
{
	WpeJavaSource *s = wpe_javasrc_of_text(text, strlen(text), loose_file);
	const char *here = strstr(text, "HERE"), *got, *p;
	int line = 1, same;

	for (p = text; p < here; p++)
		if (*p == '\n')
			line++;
	got = s ? wpe_javasrc_class_at(s, line) : NULL;
	same = (!got && !name) || (got && name && !strcmp(got, name));
	if (!same)
		printf("line %d is in %s\n", line, got ? got : "(none)");
	wpe_javasrc_free(s);
	return same;
}

static void test_the_package(void)
{
	CHECK(package_is("package app;\nclass A {}", "app"));
	CHECK(package_is("  package a . b /* x */ . c ;", "a.b.c"));
	CHECK(package_is("/* package no; */ // package no;\npackage yes;", "yes"));
	CHECK(package_is("class A { String s = \"package no;\"; }", ""));
	CHECK(package_is("/* package no; */ class A { }", ""));
	CHECK(package_is("import package1.X; class A { }", ""));
	CHECK(package_is("package app", ""));
	CHECK(package_is("package a b;", ""));
	CHECK(package_is("", ""));
	CHECK(package_is("/* never closed", ""));
	CHECK(package_is("package pa\303\261;", "pa\303\261"));
}

static void test_members(void)
{
	CHECK(class_is("class A {\n HERE\n}", "A"));
	CHECK(class_is("class A {\n}\nclass B {\n HERE\n}", "B"));
	CHECK(class_is("class A {\n class B { class C {\n HERE\n}}}", "A$B$C"));
	CHECK(class_is("class A {\n interface B { }\n HERE\n}", "A"));
	CHECK(class_is("class A {\n enum E { X, Y;\n HERE\n } }", "A$E"));
	CHECK(class_is("class A {\n record R(@N({1}) int a) {\n HERE\n } }", "A$R"));
	CHECK(class_is("class A {\n @interface N {\n HERE\n } }", "A$N"));
	CHECK(class_is("class A<T extends B<T>> extends C implements D, E {\nHERE\n}", "A"));
	CHECK(class_is("import x;\nHERE\nclass A { }", NULL));
}

static void test_classes_in_methods(void)
{
	CHECK(class_is("class A { void f() {\n class L {\n HERE\n }}}", "A$1L"));
	CHECK(class_is("class A { void f() { class L { } }\n void g() { class L {\n HERE\n }}}",
	               "A$2L"));
	CHECK(class_is("class A { void f() {\n new B() {\n HERE\n };}}", "A$1"));
	CHECK(class_is("class A { B b = new B() { };\n B c = new B() {\n HERE\n };}", "A$2"));
	CHECK(class_is("class A { B b = new a.B<X, Y[]>(f(1), 2) {\n HERE\n };}", "A$1"));
	CHECK(class_is("class A { B b = new B() { C c = new C() {\n HERE\n };};}", "A$1$1"));
	CHECK(class_is("class A { B b = new B(new C() { }) {\n HERE\n };}", "A$2"));
	CHECK(class_is("enum E { X {\n HERE\n }; }", "E$1"));
	CHECK(class_is("enum E { X, Y(3) {\n HERE\n }, Z; }", "E$1"));
	/* the statement that makes one is the outer class's */
	CHECK(class_is("class A { void f() {\n HERE = new B() {\n };}}", "A"));
}

static void test_what_opens_no_class(void)
{
	CHECK(class_is("class A { int[] a = new int[] {\n HERE\n };}", "A"));
	CHECK(class_is("class A { void f() { if (new B().g()) {\n HERE\n }}}", "A"));
	CHECK(class_is("class A { void f() { new B(); {\n HERE\n }}}", "A"));
	CHECK(class_is("class A { R r = () -> {\n HERE\n };}", "A"));
	CHECK(class_is("class A { Object o = B.class; void f() {\n HERE\n }}", "A"));
	CHECK(class_is("class A { int record = 1; void g() { record(record); {\n HERE\n }}}", "A"));
	CHECK(class_is("enum E { X; void f() { {\n HERE\n } } }", "E"));
	CHECK(class_is("class A { char c = '{', d = '\\'', e = '\"';\n HERE\n}", "A"));
	CHECK(class_is("class A { String s = \"\\\" class B {\";\n HERE\n}", "A"));
	CHECK(class_is("class A { String s = \"\"\"\n \" class B { \\\"\"\" \"\"\";\n HERE\n}", "A"));
	CHECK(class_is("}}))\nclass A {\n HERE\n}", "A"));
}

/* "record" is a word like any other where no record is declared. */
static void test_a_name_called_record(void)
{
	CHECK(class_is("class A { void f() { if (record instanceof B) { if (b) {\n HERE\n }}}}", "A"));
	CHECK(class_is("class A { void f() { while (record instanceof B) { R r = () -> {\n HERE\n };}}}",
	               "A"));
	CHECK(class_is("class A { record r = new record(); {\n HERE\n }}", "A"));
}

/* What follows the brace that ends a class without a name is the statement's
   that made it, and has its code in the class around. */
static void test_the_line_that_ends_a_class_without_a_name(void)
{
	CHECK(class_is("class A { void f() {\n new B() {\n int c;\n }.HERE();}}", "A"));
	CHECK(class_is("class A { void f() {\n g(new B() {\n void c() {\n } }, HERE);}}", "A$1"));
}

/* An annotation's own parentheses are not those of what is made. */
static void test_an_annotated_class_without_a_name(void)
{
	CHECK(class_is("class A { B b = new @N(\"x\") B() {\n HERE\n };}", "A$1"));
	CHECK(class_is("class A { B b = new @m.N @O(1) m.B<>() {\n HERE\n };}", "A$1"));
	CHECK(class_is("class A { B b = new @N(1) B[] {\n HERE\n };}", "A"));
}

/* A quote the user has not closed yet ends with its line. */
static void test_a_quote_not_closed(void)
{
	CHECK(class_is("class A { String s = \"\n; class B {\n HERE\n } }", "A$B"));
	CHECK(class_is("class A { char c = '\n; class B {\n HERE\n } }", "A$B"));
}

/* A file with a main and no class around it: javac names the class by the
   file, and what is declared in the file lies in that class. */
static void test_a_file_without_a_class_around_it(void)
{
	loose_file = "Loose";
	CHECK(class_is("class In {\n HERE\n}\nvoid main() { }", "Loose$In"));
	CHECK(class_is("void main() { }\nstatic class In { class B {\n HERE\n}}", "Loose$In$B"));
	CHECK(class_is("void main() { new R() {\n HERE\n }; }", "Loose$1"));
	CHECK(class_is("R r = new R() {\n HERE\n };\nvoid main() { }", "Loose$1"));
	CHECK(class_is("void main() { class L {\n HERE\n } }", "Loose$1L"));
	CHECK(class_is("void main() {\n HERE\n }", NULL));
	CHECK(class_is("@N({1}) class In {\n HERE\n}", "In"));
	loose_file = "";
}

static void test_what_a_file_declares(void)
{
	const char *text = "class A { class B { } } class C { }";
	WpeJavaSource *s = wpe_javasrc_of_text(text, strlen(text), "");

	CHECK(s && wpe_javasrc_declares(s, "A") && wpe_javasrc_declares(s, "A$B"));
	CHECK(s && wpe_javasrc_declares(s, "C") && !wpe_javasrc_declares(s, "B"));
	wpe_javasrc_free(s);
}

static void test_the_folder_the_packages_lie_in(void)
{
	char root[32];

	CHECK(!wpe_javasrc_root("/s/com/x/", "com.x", root, sizeof root) && !strcmp(root, "/s"));
	CHECK(!wpe_javasrc_root("/s/app", "app", root, sizeof root) && !strcmp(root, "/s"));
	CHECK(!wpe_javasrc_root("/app", "app", root, sizeof root) && !strcmp(root, "/"));
	CHECK(wpe_javasrc_root("/s/myapp", "app", root, sizeof root) && !root[0]);
	CHECK(wpe_javasrc_root("/s/x", "com.x", root, sizeof root) && !root[0]);
	CHECK(wpe_javasrc_root("/s", "", root, sizeof root) && !root[0]);
	CHECK(wpe_javasrc_root("/a/folder/whose/name/is/too/long/for/it/app", "app", root,
	                       sizeof root) && !root[0]);
}

static void test_the_options(void)
{
	static const char *const d[] = { "-d", NULL };
	static const char *const cp[] = { "-cp", "--class-path", NULL };
	char out[16];

	CHECK(wpe_javasrc_option("-g -d ../out -Xlint", d, out, sizeof out) && !strcmp(out, "../out"));
	CHECK(wpe_javasrc_option("-d a  -d b", d, out, sizeof out) && !strcmp(out, "b"));
	CHECK(!wpe_javasrc_option("-g -deprecation x", d, out, sizeof out) && !out[0]);
	CHECK(!wpe_javasrc_option("-d", d, out, sizeof out));
	CHECK(!wpe_javasrc_option(NULL, d, out, sizeof out));
	CHECK(wpe_javasrc_option("--class-path=x.jar", cp, out, sizeof out) && !strcmp(out, "x.jar"));
}

/* A pipe of a source's name has no text to wait for. */
static void test_a_pipe_is_not_read(void)
{
	char name[64];

	snprintf(name, sizeof name, "test_javasrc.%d.java", (int)getpid());
	CHECK(mkfifo(name, 0600) == 0);
	CHECK(wpe_javasrc_read(name) == NULL);
	unlink(name);
	CHECK(wpe_javasrc_read(name) == NULL);
}

int main(void)
{
	test_the_package();
	test_members();
	test_classes_in_methods();
	test_what_opens_no_class();
	test_a_name_called_record();
	test_the_line_that_ends_a_class_without_a_name();
	test_an_annotated_class_without_a_name();
	test_a_quote_not_closed();
	test_a_file_without_a_class_around_it();
	test_what_a_file_declares();
	test_the_folder_the_packages_lie_in();
	test_the_options();
	test_a_pipe_is_not_read();
	if (fails) {
		printf("%d failure(s)\n", fails);
		return 1;
	}
	printf("test_javasrc: all checks passed\n");
	return 0;
}
