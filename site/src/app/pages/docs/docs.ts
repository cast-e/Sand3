import { Component, OnInit, inject, signal } from '@angular/core';
import { CommonModule } from '@angular/common';
import { ApiService } from '../../core/services/api.service';
import { MarkdownPipe } from '../../core/pipes/markdown.pipe';

@Component({
  selector: 'app-docs',
  standalone: true,
  imports: [CommonModule, MarkdownPipe],
  templateUrl: './docs.html',
  styleUrl: './docs.scss'
})
export class DocsComponent implements OnInit {
  private api = inject(ApiService);

  configContent = signal<string>('');
  source = signal<string>('');
  loading = signal<boolean>(true);
  error = signal<string>('');

  ngOnInit() {
    this.api.getConfigDocs().subscribe({
      next: (data) => {
        this.configContent.set(data.content);
        this.source.set(data.source || '');
        this.loading.set(false);
      },
      error: (err) => {
        console.error('Failed to load CONFIG.md', err);
        this.error.set('Could not load configuration documentation.');
        this.loading.set(false);
      }
    });
  }
}
