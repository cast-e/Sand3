import { Pipe, PipeTransform, inject } from '@angular/core';
import { DomSanitizer, SafeHtml } from '@angular/platform-browser';
import { marked } from 'marked';

@Pipe({
  name: 'markdown',
  standalone: true
})
export class MarkdownPipe implements PipeTransform {
  private sanitizer = inject(DomSanitizer);

  transform(content: string | null | undefined): SafeHtml {
    if (!content) return '';
    try {
      const renderer = new marked.Renderer();
      renderer.heading = ({ tokens, depth }) => {
        const html = renderer.parser.parseInline(tokens);
        const plain = html.replace(/<[^>]+>/g, '');
        const slug = plain
          .toLowerCase()
          .trim()
          .replace(/[^\w\s-]/g, '')
          .replace(/\s+/g, '-');
        return `<h${depth} id="${slug}">${html}</h${depth}>\n`;
      };
      const rawHtml = marked.parse(content, { gfm: true, breaks: true, renderer }) as string;
      return this.sanitizer.bypassSecurityTrustHtml(rawHtml);
    } catch {
      return content;
    }
  }
}
