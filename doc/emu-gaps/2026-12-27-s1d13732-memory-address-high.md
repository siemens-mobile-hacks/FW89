# The S1D13732 ignores the memory address's high part when it is written last

- Phones: s66, s65, cx75, m75
- Status: open, seen in the source of 4338c1f979

## What happens

`s1d13732_write_reg()` takes the memory address only when register 0022 (low) is written, with whatever 0024 (high) holds
then. A write of 0024 after it has no effect until the next write of 0022.

## What should happen

Both parts count. The stocks write 0022 first and 0024 after it, then transfer (S66v34 A096EF6C, CX75v25 A0ABCADC and
A0ABFD00), and read pictures that cross a 64 KB boundary, after which 0024 has another value than at the start.

## Minimal reproducer

Read from address FFFE two words (0024 becomes 1), then write 0022 = 0101, 0024 = 0 and read a word through 0028:
it comes from 10100, not 100.

## Effect on FW89

It writes the registers in the stocks' order, so in an emulator with a camera only the first picture would be right.
