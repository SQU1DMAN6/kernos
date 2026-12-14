#ifndef PIC_H
#define PIC_H

#define PIC_VECTOR 0x20

void pic_remap_and_mask (void);
void pic_unmask (unsigned irq);
int pic_irq_spurious (unsigned irq);
void pic_acknowledge (unsigned irq);

#endif
