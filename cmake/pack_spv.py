import sys
input_file, output_file, name = sys.argv[1], sys.argv[2], sys.argv[3]
with open(input_file, 'rb') as f:
    data = f.read()
lines = []
for i in range(0, len(data), 12):
    chunk = data[i:i+12]
    lines.append('  ' + ', '.join(f'0x{b:02x}' for b in chunk))
body = ',\n'.join(lines)
content = f"alignas(4) unsigned char {name}[] = {{\n{body}\n}};\nunsigned int {name}_len = {len(data)};\n"
with open(output_file, 'w') as f:
    f.write(content)

