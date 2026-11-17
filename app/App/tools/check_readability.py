"""检查App生产C/H的基本可读性；注释内容和命名仍需人工通读。"""
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[2]
LAYERS = ("app", "service", "driver", "bsp")
LEXEMES = re.compile(
    r'/\*.*?\*/|//[^\n]*|"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|'
    r'\b\w+\b|[^\w\s]', re.S
)


def masked_source(source):
    """屏蔽注释、字符串及预处理行，保留偏移/换行供定位。"""
    def blank(match):
        value = match[0]
        if value.startswith(('/*', '//', '"', "'")):
            return re.sub(r'[^\n]', ' ', value)
        return value

    masked = LEXEMES.sub(blank, source)
    continuation = False
    lines = []
    for line in masked.splitlines(keepends=True):
        directive = continuation or line.lstrip().startswith('#')
        continuation = directive and line.rstrip().endswith('\\')
        lines.append(re.sub(r'[^\n]', ' ', line) if directive else line)
    return ''.join(lines)


def inspect(path):
    """收集密集语句、无括号分支、合并声明及缺注释的问题。"""
    source = path.read_text(encoding='utf-8-sig')
    masked = masked_source(source)
    failures = []

    def report(offset, message):
        line = masked.count('\n', 0, offset) + 1
        failures.append(f'{path.relative_to(ROOT)}:{line}: {message}')

    tokens = list(re.finditer(r'\w+|[^\w\s]', masked))
    parens = 0
    semicolon_lines = set()
    for index, token in enumerate(tokens):
        value = token[0]
        if value == '(':
            parens += 1
        elif value == ')':
            parens -= 1
        elif value == ';' and parens == 0:
            line = masked.count('\n', 0, token.start())
            if line in semicolon_lines:
                report(token.start(), '一行包含多条语句或成员声明')
            semicolon_lines.add(line)

        if value in ('if', 'for', 'while', 'switch'):
            # do {...} while (...)中的while不是新的循环体。
            if value == 'while' and index and tokens[index - 1][0] == '}':
                continue
            cursor = index + 1
            if cursor >= len(tokens) or tokens[cursor][0] != '(':
                continue
            depth = 0
            while cursor < len(tokens):
                item = tokens[cursor][0]
                depth += (item == '(') - (item == ')')
                cursor += 1
                if depth == 0:
                    break
            if cursor < len(tokens) and tokens[cursor][0] != '{':
                report(token.start(), '条件/循环体必须使用完整大括号')
        if value == 'else' and index + 1 < len(tokens):
            if tokens[index + 1][0] not in ('{', 'if'):
                report(token.start(), 'else分支必须使用完整大括号')

    # 跳过括号内的调用参数，只拒绝声明层的逗号；兼顾带初始化的多变量声明。
    declaration = r'\b(?:u?int\d+_t|unsigned|int|bool|char)\s+([*\w][^;{}]*);'
    for match in re.finditer(declaration, masked):
        # 正则也可能从函数形参中途匹配；括号不平衡说明不是完整变量声明。
        if match[1].count('(') != match[1].count(')'):
            continue
        depth = 0
        for character in match[1]:
            depth += (character in '([') - (character in ')]')
            if character == ',' and depth == 0:
                report(match.start(), '变量或结构体成员须分开声明')
                break

    for enum in re.finditer(r'\benum(?:\s+\w+)?\s*\{[^}]*\}', masked, re.S):
        # 从屏蔽后的枚举体找成员，再回原文检查紧邻说明，单行枚举也不能漏检。
        body_start = masked.index('{', enum.start()) + 1
        body = masked[body_start:enum.end() - 1]
        member_lines = set()
        for member in re.finditer(r'(?:^|,)\s*(\w+)', body):
            offset = body_start + member.start(1)
            line = masked.count('\n', 0, offset)
            if line in member_lines:
                report(offset, '枚举成员须各占一行')
            member_lines.add(line)
            end = source.find('\n', offset)
            tail = source[offset:end if end >= 0 else len(source)]
            if not re.search(r'/\*.*[\u3400-\u9fff].*\*/', tail):
                report(offset, '枚举成员缺少逐项中文说明')

    definition = r'^([A-Za-z_][\w \t*]*?\b(\w+)\([^;{}]*\))\s*\{'
    for function in re.finditer(definition, masked, re.M):
        prefix = source[:function.start()].rstrip()
        comment = re.search(r'/\*([^*]|\*(?!/))*\*/$', prefix, re.S)
        if not comment or not re.search(r'[\u3400-\u9fff]', comment[0]):
            report(function.start(), '函数定义前缺少中文用途说明')
    return failures


def main():
    files = sorted(path for layer in LAYERS for path in (ROOT / 'App' / layer).glob('*.[ch]'))
    failures = [issue for path in files for issue in inspect(path)]
    if failures:
        raise SystemExit('\n'.join(failures))
    print(f'PASS: readability structure/comments checked in {len(files)} production C/H files; '
          'manual review still required')


if __name__ == '__main__':
    main()
